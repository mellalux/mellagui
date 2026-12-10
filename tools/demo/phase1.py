#!/usr/bin/env python3
"""Phase 1: the login screen (kiosk compositor + the greeter in --demo mode), recorded by mellagui-record. usage: phase1.py [OUT.mp4]"""
import sys, time, subprocess, os, tempfile, signal, shutil
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from demolib import *
OUT = W(sys.argv[1] if len(sys.argv) > 1 else 'p1.mp4')
t = tempfile.mkdtemp(prefix='mgp1')
env = dict(os.environ, XDG_RUNTIME_DIR=t, WAYLAND_DISPLAY='gk0', XDG_CONFIG_HOME=t + '/c', XDG_DATA_HOME=t + '/d', XDG_CACHE_HOME=t + '/x', HOME=t,
           MELLAGUI_RECORD_DIR=t + '/rec', MELLAGUI_RECORD_SYSTEM_SRC='none', MELLAGUI_RECORD_MIC_SRC='none', MELLAGUI_RECORD_VIEWER='none')
comp = subprocess.Popen([ROOT + '/build/mellagui', '--backend', 'headless', '--kiosk', '--size', '1280x720', '--socket', 'gk0', '--control', t + '/ctl',
                         '--exec', ROOT + '/build/mellagui-greeter --demo'], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
class S:                                  # the pointer helpers of Session, on this compositor
    pass
from demolib import Session
s = Session.__new__(Session); s.ctl = None; s.pos = (640, 360)
rec = None
try:
    for _ in range(100):
        if os.path.exists(t + '/ctl'): break
        time.sleep(0.05)
    s.ctl = Ctl(t + '/ctl'); time.sleep(2.5)
    rec = subprocess.Popen([ROOT + '/build/mellagui-record', '--start', '--fps', '30', '--duration', '120', '--name', 'p1.mp4'], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    rec.stdout.readline(); t0 = time.time(); time.sleep(3.0)
    s.move(700, 330, 0.8); time.sleep(0.6)
    s.click(695, 293, sec=0.8); time.sleep(1.2)                      # Mella
    s.click(640, 392, sec=0.6); time.sleep(0.4)                      # the password field
    s.type('demo', 0.22); time.sleep(0.8)
    s.tap('\n'); time.sleep(4.0)                                     # the welcome card
finally:
    if rec and rec.poll() is None:
        rec.send_signal(signal.SIGINT)
        try: rec.wait(30)
        except Exception: rec.kill()
    f = t + '/rec/p1.mp4'
    if os.path.exists(f): shutil.copy(f, OUT); print('saved', OUT, round(time.time() - t0, 1), 's', file=sys.stderr)
    comp.terminate(); comp.wait(); shutil.rmtree(t, ignore_errors=True)
