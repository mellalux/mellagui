#!/usr/bin/env python3
"""The screensaver's room with Tom and Filip in view: mellagui-matrix (the program the saver starts) full screen from a fixed moment, recorded. usage: saverclip.py [OUT.mp4]"""
import sys, os, time, subprocess, signal, shutil; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from demolib import *
s = Session()
rec = None
try:
    time.sleep(1.5)
    rec = subprocess.Popen([ROOT + '/build/mellagui-record', '--start', '--fps', '30', '--duration', '60', '--name', 'sv.mp4'], env=s.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    rec.stdout.readline(); time.sleep(0.5)
    s.start('mellagui-matrix', '--seed', '1', '--at', '0')           # the same program the screensaver starts, fullscreen, from a moment where Tom and Filip are in view
    time.sleep(17)
    rec.send_signal(signal.SIGINT); rec.wait(40)
    shutil.copy(s.tmp + '/rec/sv.mp4', W(sys.argv[1] if len(sys.argv) > 1 else 'sv.mp4')); print('saved')
finally: s.close()
