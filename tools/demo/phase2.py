#!/usr/bin/env python3
"""Phases 2 and 3: the desktop (recorded by mellagui-record, with sound) and the lock screen (dump frames). usage: phase2.py [P2.mp4 [P3.mp4]]; needs the null sink mgdemo (make.sh makes it)"""
import math
import sys, time, signal, shutil, subprocess, re, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from demolib import *
O = WORK + '/'
OUT2, OUT3 = W(sys.argv[1] if len(sys.argv) > 1 else 'p2.mp4'), W(sys.argv[2] if len(sys.argv) > 2 else 'p3.mp4')
TOMDUMP = O + 'tom.state'
if os.path.exists(TOMDUMP): os.remove(TOMDUMP)
os.environ['MELLAGUI_TOM_DUMP'] = TOMDUMP
open(O + 'demo.conf', 'w').write(subprocess.run([ROOT + '/build/mellagui', '--print-config'], capture_output=True, text=True).stdout)
s = Session(extra=['--config', O + 'demo.conf'], sound=True)
def wait(t): time.sleep(t)
def sec(title): s.mark(title); print('%6.1f  %s' % (s.marks[-1][0], title), file=sys.stderr, flush=True)
def at(app, dx, dy): w = s.win(app); return w['x'] + dx, w['y'] + dy
def tomw(): return next((w for w in s.wins() if w['app_id'] == 'mellagui.tom'), None)
def said(k):
    try: return open(TOMDUMP).read().split(k + '=')[1].split()[0]
    except Exception: return ''
def dock_icons():
    d = {}
    for l in s.ctl.cmd('dock'):
        m = re.match(r'icon (\d+) "([^"]*)" x=(\d+) y=(\d+) w=(\d+) h=(\d+)', l)
        if m: d[m[2]] = (int(m[3]) + int(m[5]) // 2, int(m[4]) + int(m[6]) // 2)
    return d
def ws(n): s.combo([KEY_LMETA], str(n)); wait(1.4)
def tile(side, t=1.3): s.combo([KEY_LMETA], side); wait(t)
rec = None
try:
    make_files(s); make_cameras(s); make_cloud(s); srv = make_server(s)
    s.env['MELLAGUI_SMART_DUMP'] = s.tmp + '/smart.dump'
    s.env['MELLAGUI_CHESS_DUMP'] = s.tmp + '/chess.dump'
    wait(1.5)
    s.ctl.cmd('lock set - pin 1234')
    # -- before the recording: the server window waits on workspace 2, already past its Overview page (it shows the machine's own address)
    ws(2); s.start('mellagui-server', **srv); wait(2.5); s.tap('down'); wait(0.5); tile('right', 1.2); ws(1)
    rec = subprocess.Popen([ROOT + '/build/mellagui-record', '--start', '--fps', '30', '--sound', 'system', '--duration', '900', '--name', 'p2.mp4'],
                           env=s.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    rec.stdout.readline(); s.t0 = time.time()
    s.move(640, 400, 0.01)
    sec('MellaGUI - a desktop built from scratch'); wait(3.5)

    # ---------------- Dock and launcher
    sec('Dock - the icons swell under the pointer')
    ic = dock_icons(); names = ['Launcher', 'Overview', 'Terminal', 'Files', 'Editor', 'Calculator', 'Images', 'Camera', 'Record', 'Processes', 'Settings']
    s.move(ic['Launcher'][0], 684, 1.0)
    for n in names[1:]: s.move(ic[n][0], 684, 0.38)
    for n in reversed(names[4:-1]): s.move(ic[n][0], 684, 0.3)
    s.click(ic['Calculator'][0], 684, sec=0.3); wait(2.2)                 # the dot under the icon: it runs
    s.type('6*7', 0.25); s.tap('\n'); wait(2.0)
    s.combo([KEY_LMETA], 'q'); wait(1.2)
    sec('Launcher - every program, search and a calculator')
    s.click(ic['Launcher'][0], 684, sec=0.6); wait(2.5)
    s.click(1022, 333, sec=0.7); wait(2.0); s.click(630, 579, sec=0.6); wait(1.3)       # the second page, and back
    s.type('12*7', 0.3); wait(2.2); s.tap('esc'); wait(0.6)                              # a calculation in the search
    s.type('pai', 0.3); wait(1.8); s.tap('\n'); wait(3.0)
    w = s.win('mellagui.paint'); cx, cy = w['x'] + w['w'] // 2, w['y'] + w['h'] // 2
    s.move(cx - 220, cy + 20, 0.7); s.ctl.button(272, True)
    for i in range(70):
        s.move(cx - 220 + i * 6.2, cy + 20 + 90 * math.sin(i / 70 * 2 * math.pi * 1.5), 0.035)
    s.ctl.button(272, False); wait(1.5)
    s.combo([KEY_LMETA], 'q'); wait(1.0)
    cd = s.win('mellagui.paint.card'); s.click(cd['x'] + 403, cd['y'] + 100, sec=0.7); wait(1.2)       # Discard
    s.move(640, 400, 0.5)

    # ---------------- Workspace 1: Files + Cameras
    sec('Files - two panes and previews, tiled with Super+Left')
    s.start('mellagui-files', s.home); wait(2.2); tile('left')
    def row(dy): return at('mellagui.files', 235, dy)
    s.click(*row(137)); s.tap('\n'); wait(1.2)
    s.tap('down'); s.tap(61); wait(1.8)
    for _ in range(3): s.tap('down'); wait(1.6)
    s.tap(61); wait(0.4)
    s.tap('up', 6, 0.05); s.tap('\n'); wait(1.0)
    s.click(*row(83)); s.tap('\n'); wait(1.0)
    s.tap('down'); s.tap(61); wait(1.8)
    s.tap('down'); wait(1.6); s.tap('down'); wait(1.6); s.tap('down'); wait(1.4); s.tap(61); wait(0.5)

    sec('Network cameras (here: stand-in cameras)')
    s.start('mellagui-cctv'); wait(1.5); tile('right', 1.0); wait(2.5)
    s.tap('1'); wait(2.5); s.tap('2'); wait(2.5); s.tap('s'); wait(1.5); s.tap('esc'); wait(2)

    # ---------------- Workspace 2: Smart home + Server
    sec('Workspace 2 - the smart home (Smart Life)')
    ws(2)
    s.start('mellagui-smart'); wait(2); tile('left', 1.0)
    s.type('abc123'); wait(0.4); s.tap('\n'); wait(7)
    w = s.win('mellagui.smart'); ox, oy = w['x'] + 52, w['y']
    dump = {}
    for l in open(s.tmp + '/smart.dump').read().splitlines():
        pp = l.split()
        if pp and pp[0] == 'ctl': dump[(pp[1], pp[2], pp[3])] = tuple(int(v) for v in pp[4:8])
    def sm(dev, code, kind):
        x, y, w_, h = dump[(dev, code, kind)]; return ox + x + 14, oy + y + h // 2
    wait(1); s.click(*sm('lamp', 'switch_1', 'toggle')); wait(2)
    s.click(*sm('robot', 'power_go', 'toggle')); wait(2)
    s.click(*sm('blind', 'control', 'button')); wait(2)
    s.click(*sm('desk', 'switch_2', 'toggle')); wait(2)

    sec('Server settings - services, logs, users')
    s.click(1000, 400, 0.8); wait(0.3)
    for n, d in ((1, 2.2), (2, 2.2), (4, 2.5), (1, 2.0), (2, 2.0), (1, 2.5)):
        s.tap('down', n, 0.25); wait(d)

    # ---------------- Workspace 3: Tetris + Chess
    sec('Workspace 3 - Tetris')
    ws(3)
    s.start('mellagui-tetris', '--seed', '3'); wait(1.5); tile('left', 1.0)
    for rot, dx in ((0, -3), (1, 3), (0, 0), (1, -4), (2, 2), (0, 4), (1, -2), (0, -5), (3, 0), (1, 5), (0, -1), (2, 3)):
        s.tap('up', rot, 0.12)
        s.tap('left' if dx < 0 else 'right', abs(dx), 0.08)
        s.tap(57); wait(0.55)
    wait(1)

    sec('Chess against the computer')
    s.start('mellagui-chess', '--delay', '0'); wait(1.5); tile('right', 1.0); wait(1)
    def cdump():
        t = open(s.tmp + '/chess.dump').read(); lay = dict(kv.split('=') for kv in re.search(r'^lay (.*)$', t, re.M)[1].split())
        legal = re.search(r'^legal (.*)$', t, re.M)
        return {k: int(v) for k, v in lay.items()}, (legal[1].split() if legal else []), re.search(r'thinking=(\d)', t)[1] == '1'
    def csq(name):
        lay, _, _ = cdump(); f, r = ord(name[0]) - 97, int(name[1]) - 1
        return at('mellagui.chess', lay['bx'] + f * lay['cs'] + lay['cs'] // 2, lay['by'] + (7 - r) * lay['cs'] + lay['cs'] // 2)
    for mv in ('e2e4', 'g1f3', 'd2d4', 'b1c3', 'f1c4'):
        for _ in range(60):
            lay, legal, thinking = cdump()
            if not thinking and mv in legal: break
            time.sleep(0.1)
        if mv not in legal: continue
        s.click(*csq(mv[:2]), sec=0.7); s.click(*csq(mv[2:]), sec=0.5); wait(2.2)
    wait(1.5)

    # ---------------- Workspace 4: Mahjong + Solitaire
    sec('Workspace 4 - Mahjong solitaire')
    ws(4)
    mj = s.start('mellagui-mahjong'); wait(1.5); tile('left', 1.0); wait(1)
    s.tap('h'); wait(2); s.tap('h'); wait(2)
    sec('Solitaire')
    so = s.start('mellagui-solitaire'); wait(1.5); tile('right', 1.0); wait(1); s.tap('h'); wait(2.5)
    mj.terminate(); so.terminate(); wait(1.5)

    # ---------------- Settings
    sec('Settings - the desktop options')
    s.start('mellagui-settings'); wait(2); tile('left', 1.0)
    w = s.win('mellagui.settings'); X, Y = w['x'], w['y']
    def tab(i): s.click(X + 50, Y + 26 + 32 * i, sec=0.6); wait(1.2)
    tab(4)                                                       # Desktop
    wait(1)
    sec('Tom da Cat lives on the desktop')
    s.click(X + 168, Y + 410, sec=0.7)                           # "Tom da Cat walks at the bottom of the screen"
    for _ in range(80):
        if tomw(): break
        time.sleep(0.1)
    wait(2.5)
    for _ in range(60):
        if said('state') == 'sit': break
        time.sleep(0.2)
    sec('Stroke him - and lift him by the scruff')
    for attempt in range(3):
        t_ = tomw(); s.move(t_['x'] + 120, t_['y'] + 135, 0.9)
        for k in range(8): s.move(t_['x'] + 120 + (-32 if k % 2 == 0 else 32), t_['y'] + 135, 0.22)
        if said('purr') == '1': break
        wait(0.6)
    wait(3.0)
    t_ = tomw(); s.move(t_['x'] + 120, t_['y'] + 135, 0.8); s.ctl.button(272, True); wait(0.6)
    if said('held') == '1':
        s.move(430, 330, 1.3); s.move(760, 250, 1.1); wait(0.5); s.move(560, 220, 0.9); wait(0.7)
    s.ctl.button(272, False); wait(3.0)
    sec('...and the mice come')
    for _ in range(2): s.start('mellagui-mouse')
    wait(6)
    sec('Themes - the whole desktop changes colour')
    tab(13)
    for dx in (406, 331, 256):                                   # light, graphite, colourful
        s.click(X + dx, Y + 52, sec=0.7); wait(2.4)
    sec('Screensaver - the Matrix room, with Tom and Filip')
    tab(10)
    s.click(X + 276, Y + 286, sec=0.8); s.mark('_saver_on'); wait(13)
    s.tap('esc'); s.mark('_saver_off'); wait(2)

    # ---------------- On-screen keyboard
    sec('On-screen keyboard')
    s.start('mellagui-term'); wait(1.5); tile('right', 1.0)
    out = s.ctl.cmd('osk open'); wait(1.5)
    keys = {}
    for l in s.ctl.cmd('osk'):
        m = re.match(r'key \d+ code=(\d+) .* x=(\d+) y=(\d+) w=(\d+) h=(\d+)', l)
        if m: keys[int(m[1])] = (int(m[2]) + int(m[4]) // 2, int(m[3]) + int(m[5]) // 2)
    for ch in 'echo hi mella':
        c = KEY[ch]
        if c in keys: s.click(*keys[c], sec=0.35)
    s.click(*keys[28], sec=0.4); wait(2)
    s.ctl.cmd('osk close'); wait(1.5)

    sec('Desktop overview')
    s.move(640, 300, 0.6); s.ctl.cmd('overview open'); wait(4); s.ctl.cmd('overview close'); wait(1.5)
    sec('End')
    rec.send_signal(signal.SIGINT)
    try: rec.wait(60)
    except Exception: rec.kill()
    got = [os.path.join(s.tmp, 'rec', f) for f in os.listdir(s.tmp + '/rec')]
    if got: shutil.copy(got[0], OUT2); print('saved', OUT2, file=sys.stderr)
    open(OUT2 + '.marks', 'w').write('\n'.join('%.1f\t%s' % m for m in s.marks))

    # ---------------- Phase 3: the lock screen (the recorder is not given the picture of a locked screen: dump frames)
    FPS = 20
    ff = subprocess.Popen(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', '1280x720', '-r', str(FPS), '-i', '-',
                           '-c:v', 'libx264', '-crf', '20', '-pix_fmt', 'yuv420p', OUT3], stdin=subprocess.PIPE)
    fp = s.tmp + '/f.ppm'
    def grab_for(sec_):
        end = time.time() + sec_
        while time.time() < end:
            t = time.time(); s.ctl.dump(fp); ff.stdin.write(open(fp, 'rb').read().split(b'\n', 3)[3]); time.sleep(max(0, 1 / FPS - (time.time() - t)))
    s.ctl.cmd('lock now'); grab_for(2.5)
    # move + click the keyboard button of the lock screen with frames in between
    def mv(x, y, sec_):
        x0, y0 = s.pos; n = int(sec_ * FPS)
        for i in range(1, n + 1):
            k = i / n; k = k * k * (3 - 2 * k); t = time.time()
            s.ctl.abs(x0 + (x - x0) * k, y0 + (y - y0) * k); s.ctl.dump(fp); ff.stdin.write(open(fp, 'rb').read().split(b'\n', 3)[3]); time.sleep(max(0, 1 / FPS - (time.time() - t)))
        s.pos = (x, y)
    mv(1238, 42, 1.2); s.ctl.button(272, True); s.ctl.button(272, False); grab_for(1.8)
    padkeys = {}
    for l in s.ctl.cmd('osk'):
        m = re.match(r'key \d+ code=(\d+) .* x=(\d+) y=(\d+) w=(\d+) h=(\d+)', l)
        if m: padkeys[int(m[1])] = (int(m[2]) + int(m[4]) // 2, int(m[3]) + int(m[5]) // 2)
    print('pad keys:', sorted(padkeys)[:14], file=sys.stderr)
    for ch in '12':
        c = KEY[ch]
        if c in padkeys:
            mv(padkeys[c][0], padkeys[c][1], 0.8); s.ctl.button(272, True); s.ctl.button(272, False); grab_for(0.7)
        else:
            s.ctl.tap(c); grab_for(0.7)
    grab_for(3.5)
    ff.stdin.close(); ff.wait()
    print('saved', OUT3, file=sys.stderr)
finally:
    if rec and rec.poll() is None:
        rec.send_signal(signal.SIGINT)
        try: rec.wait(60)
        except Exception: rec.kill()
    s.close()
