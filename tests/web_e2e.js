// Kiểm thử đầu-cuối bằng Playwright: đăng ký, đăng nhập, chơi một ván trên giao diện web.
const { chromium } = require('playwright');
const fs = require('fs');
const OUT = process.argv[3] || '/tmp';
const URL = process.argv[2] || 'http://localhost:8099';
const ans = {};
for (const l of fs.readFileSync(__dirname + '/../data/questions.txt', 'utf8').split('\n')) {
  const f = l.split('|'); if (f.length === 6 && !l.startsWith('#')) ans[f[0]] = f[5];
}
(async () => {
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 1100, height: 760 }, deviceScaleFactor: 1 });
  const errors = []; p.on('pageerror', e => errors.push(e.message)); p.on('console', m => { if (m.type() === 'error') errors.push(m.text()); });
  await p.goto(URL);
  await p.screenshot({ path: `${OUT}/1-auth.png` });
  await p.click('#tab-reg'); await p.fill('#user', 'webuser'); await p.fill('#pass', 'secret1');
  await p.click('#auth-btn'); await p.waitForFunction(() => document.querySelector('#auth-msg').textContent.includes('thành công'));
  console.log('dang ky ok');
  await p.fill('#pass', 'secret1'); await p.click('#auth-btn');
  await p.waitForSelector('#s-lobby:not(.hidden)');
  await p.waitForFunction(() => +document.querySelector('#lobby-count').textContent >= 3);
  await p.screenshot({ path: `${OUT}/2-lobby.png` });
  console.log('lobby ok');
  let shots = 0, rounds = 0, answeredRounds = new Set();
  const end = Date.now() + 100000;
  while (Date.now() < end) {
    if (!(await p.$('#s-over.hidden'))) break;
    const q = await p.textContent('#q-text'), round = await p.textContent('#b-round');
    const dis = await p.$$eval('.opt', bs => bs.length && bs.every(x => x.disabled));
    if (ans[q] && !answeredRounds.has(round) && !dis) {
      answeredRounds.add(round); rounds++;
      if (shots < 2) { await p.screenshot({ path: `${OUT}/3-question${shots}.png` }); shots++; }
      await p.click(`.opt[data-l="${ans[q]}"]`);
      await p.waitForTimeout(300);
      if (shots < 3) { await p.screenshot({ path: `${OUT}/4-answered.png` }); shots++; }
    }
    await p.waitForTimeout(300);
  }
  await p.waitForSelector('#s-over:not(.hidden)', { timeout: 60000 });
  await p.screenshot({ path: `${OUT}/5-over.png` });
  console.log('GAME OVER:', await p.textContent('#over-title'), '|', await p.textContent('#over-sub'));
  console.log('so cau da tra loi:', rounds, 'loi JS:', JSON.stringify(errors));
  await b.close();
})().catch(e => { console.error('E2E FAIL', e); process.exit(1); });
