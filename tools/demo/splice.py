#!/usr/bin/env python3
"""Replaces the saver's part of P2 (between the marks _saver_on and _saver_off) with sv.mp4 (1..16 s, silent). usage: splice.py P2.mp4 OUT.mp4"""
import subprocess, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from demolib import W, WORK
D = WORK + '/'
P2, OUT = W(sys.argv[1]), W(sys.argv[2])
marks = [(float(a), b) for a, b in (l.split('\t', 1) for l in open(P2 + '.marks').read().splitlines() if l.strip())]
on = next(m for m, n in marks if n == '_saver_on'); off = next(m for m, n in marks if n == '_saver_off')
SV0, SV1 = 1.0, 16.0; shift = (SV1 - SV0) - (off - on)
fc = ("[0:v]trim=0:%(on).3f,setpts=PTS-STARTPTS,fps=30,scale=1280:720,setsar=1[v0];[1:v]trim=%(a)s:%(b)s,setpts=PTS-STARTPTS,fps=30,scale=1280:720,setsar=1[v1];"
      "[0:v]trim=%(off).3f,setpts=PTS-STARTPTS,fps=30,scale=1280:720,setsar=1[v2];[v0][v1][v2]concat=n=3:v=1:a=0[v];"
      "[0:a]atrim=0:%(on).3f,asetpts=N/SR/TB,aresample=48000,aformat=channel_layouts=stereo[a0];[2:a]atrim=0:%(len).3f,asetpts=N/SR/TB[a1];"
      "[0:a]atrim=%(off).3f,asetpts=N/SR/TB,aresample=48000,aformat=channel_layouts=stereo[a2];[a0][a1][a2]concat=n=3:v=0:a=1[a]") % dict(on=on, off=off, a=SV0, b=SV1, len=SV1 - SV0)
subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-i', P2, '-i', W('sv.mp4'), '-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=stereo', '-filter_complex', fc,
                '-map', '[v]', '-map', '[a]', '-c:v', 'libx264', '-crf', '18', '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-b:a', '192k', OUT], check=True)
out = []
for m, n in marks:
    if n.startswith('_'): continue
    out.append((m + (shift if m >= off else 0.0), n))
out = [(m, n) for m, n in out]
open(OUT + '.marks', 'w').write('\n'.join('%.1f\t%s' % x for x in out))
print('spliced', on, off, 'shift', shift)
