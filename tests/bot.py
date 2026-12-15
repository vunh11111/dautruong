#!/usr/bin/env python3
"""Bot kiểm thử: nói đúng giao thức nhị phân của server (khung: op 1B | len 2B BE | payload).
Dùng làm thư viện cho tests/scenarios.py, hoặc chạy trực tiếp để thử tải:
    python3 tests/bot.py --bots 20 --acc 0.7        (cần server đang chạy, có admin/admin123)"""
import argparse, os, random, socket, struct, threading, time, queue

OPS = {1: 'REGISTER', 2: 'LOGIN', 3: 'LOGOUT', 4: 'START', 5: 'ANSWER', 6: 'SKIP',
       0x81: 'OK', 0x82: 'ERR', 0x83: 'LOBBY', 0x84: 'GAME_START', 0x85: 'QUESTION', 0x86: 'SUB_TIME_UP',
       0x87: 'TURN_RESULT', 0x88: 'SCOREBOARD', 0x89: 'MAIN_IS', 0x8A: 'ELIMINATED', 0x8B: 'GAME_OVER'}
CODE = {v: k for k, v in OPS.items()}

HERE = os.path.dirname(os.path.abspath(__file__))


def load_answers(path=os.path.join(HERE, '..', 'data', 'questions.txt')):
    ans = {}
    for line in open(path, encoding='utf-8'):
        line = line.rstrip('\n')
        if not line or line.startswith('#'):
            continue
        f = line.split('|')
        if len(f) == 6:
            ans[f[0]] = f[5]
    return ans


ANSWERS = load_answers()


class Conn:
    def __init__(self, host='127.0.0.1', port=5500):
        self.s = socket.create_connection((host, port))
        self.buf = b''
        self.log = []            # (thời điểm, tên_op, payload)
        self.q = queue.Queue()
        self.alive = True
        threading.Thread(target=self._reader, daemon=True).start()

    def send(self, op, payload=''):
        p = payload.encode('utf-8')
        self.s.sendall(bytes([CODE[op]]) + struct.pack('>H', len(p)) + p)

    def _reader(self):
        try:
            while True:
                d = self.s.recv(4096)
                if not d:
                    break
                self.buf += d
                while len(self.buf) >= 3:
                    n = struct.unpack('>H', self.buf[1:3])[0]
                    if len(self.buf) < 3 + n:
                        break
                    op = OPS.get(self.buf[0], hex(self.buf[0]))
                    pay = self.buf[3:3 + n].decode('utf-8')
                    self.buf = self.buf[3 + n:]
                    m = (time.time(), op, pay)
                    self.log.append(m)
                    self.q.put(m)
        except OSError:
            pass
        self.alive = False
        self.q.put((time.time(), 'CLOSED', ''))

    def wait(self, op, timeout=10, pred=None):
        end = time.time() + timeout
        while time.time() < end:
            try:
                m = self.q.get(timeout=max(0.01, end - time.time()))
            except queue.Empty:
                break
            if m[1] == op and (pred is None or pred(m[2])):
                return m
            if m[1] == 'CLOSED':
                return None
        return None

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass


def login(name, pw, host='127.0.0.1', port=5500, register=True):
    c = Conn(host, port)
    if register:
        c.send('REGISTER', f'{name}|{pw}')
        c.wait('OK', 3)  # hoặc ERR (đã tồn tại) - bỏ qua
        c.q.queue.clear() if False else None
    c.send('LOGIN', f'{name}|{pw}')
    while True:
        m = c.wait('OK', 5, lambda p: p.startswith('2|')) or None
        if m is None:
            raise RuntimeError(f'{name}: dang nhap that bai: {[x for x in c.log if x[1]=="ERR"]}')
        return c, m[2].split('|')[1]


class Bot(threading.Thread):
    """policy(info) -> (delay_giây, 'A'..'D' | 'RIGHT' | 'WRONG' | 'SKIP' | None)
       info: dict(round, phase, role, sec, correct)"""
    def __init__(self, name, policy, host='127.0.0.1', port=5500, login_name=None):
        super().__init__(daemon=True)
        self.name, self.policy, self.host, self.port = name, policy, host, port
        self.login_name = login_name or ('P_' + name if len(name) < 3 else name)
        self.c = None
        self.events = []
        self.scoreboards = []
        self.over = None
        self.eliminated = None
        self.ready = threading.Event()

    def run(self):
        self.c, _ = login(self.login_name, 'pw1234', self.host, self.port)
        self.ready.set()
        while True:
            m = self.c.q.get()
            t, op, p = m
            self.events.append((op, p))
            if op == 'SCOREBOARD':
                self.scoreboards.append(p)
            elif op == 'ELIMINATED':
                self.eliminated = p
            elif op == 'GAME_OVER':
                self.over = p
            elif op == 'CLOSED':
                return
            elif op == 'QUESTION':
                f = p.split('|')
                info = dict(round=int(f[0]), phase=f[1], role=f[2], sec=int(f[3]), q=f[4],
                            correct=ANSWERS.get(f[4]))
                if info['role'] in ('OBS',):
                    continue
                threading.Thread(target=self._act, args=(info,), daemon=True).start()

    def _act(self, info):
        try:
            self._act2(info)
        except OSError:
            pass

    def _act2(self, info):
        d, a = self.policy(self.name, info)
        if a is None:
            return
        time.sleep(d)
        if a == 'SKIP':
            self.c.send('SKIP', str(info['round']))
            return
        if a == 'RIGHT':
            a = info['correct']
        elif a == 'WRONG':
            a = next(x for x in 'ABCD' if x != info['correct'])
        self.c.send('ANSWER', f"{info['round']}|{a}")

    def last_scores(self):
        if not self.scoreboards:
            return {}
        return {e.split(':')[0]: (int(e.split(':')[1]), e.split(':')[2]) for e in self.scoreboards[-1].split(';')}


def random_policy(acc, maxdelay):
    def pol(name, info):
        return random.uniform(0.05, maxdelay), ('RIGHT' if random.random() < acc else 'WRONG')
    return pol


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--port', type=int, default=5500)
    ap.add_argument('--bots', type=int, default=10)
    ap.add_argument('--acc', type=float, default=0.7)
    ap.add_argument('--delay', type=float, default=1.5)
    ap.add_argument('--admin', default='admin')
    ap.add_argument('--adminpw', default='admin123')
    a = ap.parse_args()
    run = int(time.time()) % 100000
    bots = [Bot(f'bot{run}_{i}', random_policy(a.acc, a.delay), a.host, a.port) for i in range(a.bots)]
    for b in bots:
        b.start()
        b.ready.wait(5)
    adm, role = login(a.admin, a.adminpw, a.host, a.port, register=False)
    print('admin role:', role)
    time.sleep(0.5)
    adm.send('START')
    m = adm.wait('GAME_OVER', 600)
    print('GAME_OVER:', m[2] if m else None)
    print('thong ke:', sum(1 for b in bots if b.eliminated), 'bi loai /', a.bots)


if __name__ == '__main__':
    main()
