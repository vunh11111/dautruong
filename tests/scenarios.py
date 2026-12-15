#!/usr/bin/env python3
"""Kịch bản kiểm thử theo đặc tả (ví dụ 1-4 và các luật đã chốt).
Chạy:  python3 tests/scenarios.py      (tự mở server tạm ở cổng 5590, thời gian rút ngắn)"""
import os, subprocess, sys, tempfile, time, shutil
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bot import Bot, login, ANSWERS

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
PORT = 5590
fails = []


def check(cond, msg):
    print(('  ok   ' if cond else '  LOI  ') + msg)
    if not cond:
        fails.append(msg)


def start_server():
    d = tempfile.mkdtemp()
    acc = os.path.join(d, 'account.txt')
    subprocess.run([f'{ROOT}/bin/server', '--mkadmin', 'admin', 'admin123', '-a', acc], check=True, capture_output=True)
    p = subprocess.Popen([f'{ROOT}/bin/server', '-p', str(PORT), '-a', acc, '-q', f'{ROOT}/data/questions.txt',
                          '-l', os.path.join(d, 's.log'), '--udp', '5591', '--mcast', '5592',
                          '--qual', '2', '--sub', '2', '--main', '4', '--pause', '250'],
                         stderr=subprocess.DEVNULL)
    time.sleep(0.4)
    return p, d


def run(scenario, names, script, wait_over=20):
    """script: {tên: hàm policy(name, info)}; trả về (bots, GAME_OVER payload)"""
    srv, d = start_server()
    try:
        bots = {n: Bot(n, script[n], port=PORT) for n in names}
        for b in bots.values():
            b.start(); b.ready.wait(5)
        adm, role = login('admin', 'admin123', port=PORT, register=False)
        assert role == 'ADMIN'
        time.sleep(0.3)
        adm.send('START')
        m = adm.wait('GAME_OVER', wait_over)
        time.sleep(0.3)
        return bots, (m[2] if m else None), adm
    finally:
        srv.terminate(); srv.wait(); shutil.rmtree(d, ignore_errors=True)


def scripted(table):
    """table[(tên)] = [hành động lượt 1, lượt 2, ...] áp dụng cho từng QUESTION; phần tử = (delay, action) hoặc None"""
    cnt = {}
    def mk(name):
        def pol(_n, info):
            i = cnt.get(name, 0); cnt[name] = i + 1
            seq = table[name]
            return seq[i] if i < len(seq) else (0.1, 'WRONG')
        return pol
    return {n: mk(n) for n in table}


def test_example1_and_main_win():
    print('Vi du 1 + 4: chinh dung, 2 phu sai bi loai, sau do chinh thang')
    # Câu 1 (QUALIFY): A nhanh nhất đúng. Lượt 2: A đúng; B,C sai; D,E đúng. Lượt 3: A đúng, D,E sai -> A thắng.
    t = {'A': [(0.1, 'RIGHT'), (0.3, 'RIGHT'), (0.3, 'RIGHT')],
         'B': [(0.5, 'WRONG'), (0.3, 'WRONG')],
         'C': [(0.5, 'WRONG'), (0.3, 'WRONG')],
         'D': [(0.5, 'WRONG'), (0.3, 'RIGHT'), (0.3, 'WRONG')],
         'E': [(0.5, 'WRONG'), (0.4, 'RIGHT'), (0.3, 'WRONG')]}
    bots, over, _ = run('ex1', list(t), scripted(t))
    check(over is not None and over.startswith('MAIN_WIN|P_A|'), f'GAME_OVER = {over}')
    sb = bots['A'].scoreboards
    check(any('A:30:A' in s and 'B:10:E' in s and 'C:10:E' in s and 'D:10:A' in s for s in sb), 'sau luot 2: A=30, B,C bi loai')
    check(over and over.endswith('|50'), 'A thang voi 50 diem (30 + 2x10)')
    check(bots['B'].eliminated == 'WRONG', 'B bi loai voi ly do WRONG')


def test_main_wrong_remainder():
    print('Vi du 2: chinh sai, chia du cho nguoi dung nhanh nhat')
    # Lượt 2: A bỏ qua -> mất 5; quỹ = 5 + 10 (B sai) = 15 chia D,E: 7 dư 1 cho D. B bị loại.
    # Lượt 3: A trả lời sai -> A bị loại, 5 điểm chia cho D,E: 2 dư 1 cho D; D lên chính.
    t = {'A': [(0.1, 'RIGHT'), (2.5, 'SKIP'), (0.3, 'WRONG')],
         'B': [(0.6, 'WRONG'), (0.3, 'WRONG')],
         'D': [(0.7, 'WRONG'), (0.3, 'RIGHT'), (0.3, 'RIGHT')],
         'E': [(0.7, 'WRONG'), (0.6, 'RIGHT'), (0.4, 'RIGHT')]}
    bots, over, _ = run('ex2', list(t), scripted(t))
    d = bots['D']
    sb = d.scoreboards
    check(any('A:5:A' in s and 'D:18:A' in s and 'E:17:A' in s and 'B:10:E' in s for s in sb), 'sau SKIP: A=5; quy 5+10=15 chia D,E = 7 du 1 -> D=18 (nhanh hon), E=17; B bi loai')
    check(any('A:0:E' in s and 'D:21:A' in s and 'E:19:A' in s for s in sb), 'sau khi chinh sai: A bi loai; 5 chia D,E = 2 du 1 -> D=21, E=19')
    check(bots['A'].eliminated == 'MAIN_WRONG', 'A bi loai voi ly do MAIN_WRONG')


def test_skip_nobody_correct():
    print('Bo qua khi khong phu nao dung: khong ai bi loai, moi nguoi mat nua diem')
    t = {'A': [(0.1, 'RIGHT'), (2.5, 'SKIP'), (0.3, 'RIGHT')],
         'B': [(0.5, 'WRONG'), (0.3, 'WRONG'), (0.3, 'WRONG')],
         'C': [(0.5, 'WRONG'), (0.3, 'WRONG'), (0.3, 'WRONG')]}
    bots, over, _ = run('skip0', list(t), scripted(t))
    sb = bots['A'].scoreboards
    check(any('A:5:A' in s and 'B:5:A' in s and 'C:5:A' in s for s in sb), 'A,B,C deu con 5 diem va deu con A (khong ai bi loai)')
    check(over is not None and over.startswith('MAIN_WIN|P_A|'), f'luot sau A dung, khong phu dung -> {over}')


def test_main_wrong_nobody():
    print('Chinh sai, khong phu dung: GAME_OVER NO_WINNER')
    t = {'A': [(0.1, 'RIGHT'), (0.3, 'WRONG')],
         'B': [(0.5, 'WRONG'), (0.3, 'WRONG')],
         'C': [(0.5, 'WRONG'), (0.3, 'WRONG')]}
    bots, over, _ = run('nw', list(t), scripted(t))
    check(over is not None and over.startswith('NO_WINNER||'), f'GAME_OVER = {over}')


def test_rules_and_errors():
    print('Loi giao thuc: skip som, round cu, admin tra loi, nguoi thuong START')
    srv, d = start_server()
    try:
        from bot import Conn
        ca, _ = login('Ann', 'pw1234', port=PORT)
        cb, _ = login('Bob', 'pw1234', port=PORT)
        adm, _ = login('admin', 'admin123', port=PORT, register=False)
        cb.send('START')
        check(cb.wait('ERR', 3, lambda p: p.startswith('15|')) is not None, 'nguoi thuong START -> ERR 15')
        adm.send('START')
        check(adm.wait('OK', 3, lambda p: p.startswith('4|')) is not None, 'admin START -> OK')
        q = adm.wait('QUESTION', 3)
        check(q is not None and q[2].split('|')[2] == 'OBS', 'admin nhan QUESTION voi role OBS')
        qa = ca.wait('QUESTION', 3)
        check(qa is not None and qa[2].split('|')[2] == 'ALL', 'nguoi choi nhan role ALL o vong chon')
        r0 = q[2].split('|')[0]
        adm.send('ANSWER', f'{r0}|A')
        check(adm.wait('ERR', 3, lambda p: p.startswith('14|')) is not None, 'admin ANSWER -> ERR 14')
        ca.send('ANSWER', f"{r0}|{ANSWERS[qa[2].split('|')[4]]}")
        q2 = ca.wait('QUESTION', 6, lambda p: p.split('|')[1] == 'M')
        check(q2 is not None and q2[2].split('|')[2] == 'MAIN', 'Ann dung dau tien -> chinh')
        qb = cb.wait('QUESTION', 3, lambda p: p.split('|')[1] == 'M')
        check(qb is not None and qb[2].split('|')[2] == 'SUB', 'Bob la phu')
        rnd = q2[2].split('|')[0]
        ca.send('SKIP', rnd)
        check(ca.wait('ERR', 3, lambda p: p.startswith('10|')) is not None, 'SKIP truoc khi het gio cua phu -> ERR 10')
        cb.send('SKIP', rnd)
        check(cb.wait('ERR', 3, lambda p: p.startswith('9|')) is not None, 'phu SKIP -> ERR 9')
        cb.send('ANSWER', '999|A')
        check(cb.wait('ERR', 3, lambda p: p.startswith('11|')) is not None, 'round sai -> ERR 11')
        cb.send('ANSWER', f'{rnd}|A')
        check(cb.wait('OK', 3, lambda p: p.startswith('5|')) is not None, 'ANSWER hop le -> OK (khong lo dung/sai)')
        cb.send('ANSWER', f'{rnd}|B')
        check(cb.wait('ERR', 3, lambda p: p.startswith('12|')) is not None, 'tra loi lan hai -> ERR 12')
        late = Conn(port=PORT)
        late.send('REGISTER', 'late1|pw1234'); late.wait('OK', 2)
        late.send('LOGIN', 'late1|pw1234')
        check(late.wait('ERR', 3, lambda p: p.startswith('7|')) is not None, 'dang nhap luc dang choi -> ERR 7')
        check(cb.wait('SUB_TIME_UP', 5, lambda p: p == rnd) is not None, 'het gio phu -> SUB_TIME_UP')
        ca.send('SKIP', rnd)
        check(ca.wait('OK', 3, lambda p: p.startswith('6|')) is not None, 'sau SUB_TIME_UP chinh duoc SKIP -> OK')
    finally:
        srv.terminate(); srv.wait(); shutil.rmtree(d, ignore_errors=True)


def test_disconnect():
    print('Mat ket noi giua tran')
    t = {'A': [(0.1, 'RIGHT'), (0.3, 'RIGHT'), (0.3, 'RIGHT')],
         'B': [(0.5, 'WRONG'), (0.3, 'WRONG'), (0.3, 'WRONG')],
         'C': [(0.5, 'WRONG'), (0.3, 'RIGHT'), (0.3, 'WRONG')]}
    srv, d = start_server()
    try:
        pol = scripted(t)
        bots = {n: Bot(n, pol[n], port=PORT) for n in t}
        for b in bots.values():
            b.start(); b.ready.wait(5)
        adm, _ = login('admin', 'admin123', port=PORT, register=False)
        time.sleep(0.3); adm.send('START')
        adm.wait('QUESTION', 3, lambda p: p.split('|')[1] == 'M')
        bots['B'].c.close()                    # B rớt mạng khi là phụ
        m = adm.wait('SCOREBOARD', 5, lambda p: 'B:10:E' in p)
        check(m is not None, 'phu mat ket noi -> bi loai ngay trong bang diem')
        over = adm.wait('GAME_OVER', 15)
        check(over is not None, f'van van ket thuc binh thuong: {over and over[2]}')
    finally:
        srv.terminate(); srv.wait(); shutil.rmtree(d, ignore_errors=True)


if __name__ == '__main__':
    for fn in [test_example1_and_main_win, test_main_wrong_remainder, test_skip_nobody_correct,
               test_main_wrong_nobody, test_rules_and_errors, test_disconnect]:
        try:
            fn()
        except Exception as e:
            import traceback; traceback.print_exc()
            fails.append(f'{fn.__name__}: {e}')
    print('\nKET QUA:', 'TAT CA DAT' if not fails else f'{len(fails)} LOI')
    sys.exit(1 if fails else 0)
