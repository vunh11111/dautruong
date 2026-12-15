#!/usr/bin/env python3
"""Hỗ trợ kiểm thử web: 2 bot + admin; admin bấm START khi thấy 'webuser' trong sảnh."""
import sys, time, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bot import Bot, random_policy, login
port = int(sys.argv[1]) if len(sys.argv) > 1 else 5500
bots = [Bot(f'bot{i}', random_policy(0.6, 2.0), port=port) for i in range(2)]
for b in bots:
    b.start(); b.ready.wait(5)
adm, _ = login('admin', 'admin123', port=port, register=False)
while adm.wait('LOBBY', 60, lambda p: 'webuser' in p) is None:
    pass
time.sleep(2)
adm.send('START')
adm.wait('GAME_OVER', 300)
time.sleep(5)
