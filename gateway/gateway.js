// gateway.js - cầu nối: trình duyệt nói WebSocket + JSON, gateway nói TCP + khung nhị phân với server C.
// Mỗi WebSocket = một kết nối TCP riêng tới server. Gateway không chứa luật chơi, chỉ dịch định dạng.
//   node gateway.js [--http 8080] [--server 127.0.0.1:5500]
const http = require('http');
const fs = require('fs');
const net = require('net');
const path = require('path');
const { WebSocketServer } = require('ws');

const args = process.argv.slice(2);
const opt = (name, def) => { const i = args.indexOf('--' + name); return i >= 0 ? args[i + 1] : def; };
const HTTP_PORT = parseInt(opt('http', process.env.PORT || '8080'), 10);
const [TCP_HOST, TCP_PORT] = opt('server', '127.0.0.1:5500').split(':');
const WEB_DIR = path.join(__dirname, '..', 'web');

// ---- bảng opcode (khớp mục 4 của đặc tả) ----
const OP = { REGISTER: 1, LOGIN: 2, LOGOUT: 3, START: 4, ANSWER: 5, SKIP: 6 };
const NAME = { 0x81: 'OK', 0x82: 'ERR', 0x83: 'LOBBY', 0x84: 'GAME_START', 0x85: 'QUESTION', 0x86: 'SUB_TIME_UP',
  0x87: 'TURN_RESULT', 0x88: 'SCOREBOARD', 0x89: 'MAIN_IS', 0x8a: 'ELIMINATED', 0x8b: 'GAME_OVER' };

function encode(op, payload) {
  const body = Buffer.from(payload, 'utf8');
  if (body.length > 4096) throw new Error('payload quá dài');
  const head = Buffer.alloc(3);
  head[0] = op;
  head.writeUInt16BE(body.length, 1);          // Length: 2 byte big-endian
  return Buffer.concat([head, body]);
}

// payload (chuỗi '|') -> đối tượng JSON dễ dùng cho trình duyệt
function decode(opcode, payload) {
  const type = NAME[opcode] || ('OP_' + opcode);
  const f = payload.split('|');
  switch (type) {
    case 'OK': return { type, req: +f[0], note: f[1] || '' };
    case 'ERR': return { type, code: +f[0], message: f[1] || '' };
    case 'LOBBY': return { type, count: +f[0], players: f[1] ? f[1].split(';') : [] };
    case 'GAME_START': return { type, count: +f[0] };
    case 'QUESTION': return { type, round: +f[0], phase: f[1], role: f[2], seconds: +f[3], question: f[4], options: f.slice(5, 9) };
    case 'SUB_TIME_UP': return { type, round: +f[0] };
    case 'TURN_RESULT': return { type, round: +f[0], result: f[1], answer: f[2], main: f[3] || '' };
    case 'SCOREBOARD': return { type, players: payload ? payload.split(';').map(e => { const [name, score, st] = e.split(':'); return { name, score: +score, out: st === 'E' }; }) : [] };
    case 'MAIN_IS': return { type, name: f[0], skips: +f[1] };
    case 'ELIMINATED': return { type, reason: f[0] };
    case 'GAME_OVER': return { type, kind: f[0], winners: f[1] ? f[1].split(',') : [], score: +f[2] };
    default: return { type, raw: payload };
  }
}

const bad = s => typeof s !== 'string' || s.includes('|') || /[\r\n\0]/.test(s);

// ---- HTTP tĩnh ----
const MIME = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.css': 'text/css', '.svg': 'image/svg+xml' };
const httpServer = http.createServer((req, res) => {
  let p = decodeURIComponent(req.url.split('?')[0]);
  if (p === '/') p = '/index.html';
  const file = path.normalize(path.join(WEB_DIR, p));
  if (!file.startsWith(WEB_DIR)) { res.writeHead(403); return res.end(); }
  fs.readFile(file, (err, data) => {
    if (err) { res.writeHead(404); return res.end('Not found'); }
    res.writeHead(200, { 'Content-Type': MIME[path.extname(file)] || 'application/octet-stream' });
    res.end(data);
  });
});

// ---- WebSocket <-> TCP ----
const wss = new WebSocketServer({ server: httpServer, path: '/ws' });
wss.on('connection', ws => {
  const sock = net.connect(+TCP_PORT, TCP_HOST);
  sock.setNoDelay(true);
  let buf = Buffer.alloc(0);                    // bộ đệm dòng byte của riêng kết nối này
  const toWeb = o => { if (ws.readyState === 1) ws.send(JSON.stringify(o)); };

  sock.on('connect', () => toWeb({ type: 'GATEWAY', status: 'connected' }));
  sock.on('data', chunk => {
    buf = Buffer.concat([buf, chunk]);
    while (buf.length >= 3) {                  // đủ 3 + Length byte mới tách một thông điệp
      const len = buf.readUInt16BE(1);
      if (buf.length < 3 + len) break;
      toWeb(decode(buf[0], buf.subarray(3, 3 + len).toString('utf8')));
      buf = buf.subarray(3 + len);
    }
  });
  sock.on('close', () => { toWeb({ type: 'GATEWAY', status: 'closed' }); ws.close(); });
  sock.on('error', e => toWeb({ type: 'GATEWAY', status: 'error', message: e.code || e.message }));

  ws.on('message', raw => {
    let m;
    try { m = JSON.parse(raw.toString()); } catch { return toWeb({ type: 'ERR', code: 1, message: 'JSON sai' }); }
    let op, payload = '';
    switch (m.op) {
      case 'REGISTER': case 'LOGIN':
        if (bad(m.user) || bad(m.pass)) return toWeb({ type: 'ERR', code: 1, message: 'Sai định dạng' });
        op = OP[m.op]; payload = `${m.user}|${m.pass}`; break;
      case 'LOGOUT': case 'START': op = OP[m.op]; break;
      case 'ANSWER': if (!/^[ABCD]$/.test(m.choice) || !Number.isInteger(m.round)) return toWeb({ type: 'ERR', code: 1, message: 'Sai định dạng' });
        op = OP.ANSWER; payload = `${m.round}|${m.choice}`; break;
      case 'SKIP': if (!Number.isInteger(m.round)) return toWeb({ type: 'ERR', code: 1, message: 'Sai định dạng' });
        op = OP.SKIP; payload = String(m.round); break;
      default: return toWeb({ type: 'ERR', code: 1, message: 'Lệnh lạ' });
    }
    sock.write(encode(op, payload));
  });
  ws.on('close', () => sock.destroy());          // đóng tab = ngắt kết nối = bị loại nếu đang chơi
  ws.on('error', () => sock.destroy());
});

httpServer.listen(HTTP_PORT, () => console.log(`Gateway: http://localhost:${HTTP_PORT}  ->  TCP ${TCP_HOST}:${TCP_PORT}`));
