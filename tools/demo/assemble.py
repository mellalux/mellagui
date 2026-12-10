#!/usr/bin/env python3
"""Joins p1 (login), p2 (desktop, with sound) and p3 (lock) into one MP4 with captions. usage: assemble.py OUT.mp4 P2.mp4 P3.mp4 INTRO.mp4|- [CAPTIONS.json] (names in the work folder)"""
import subprocess, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from demolib import W, WORK
D = WORK + '/'
OUT = W(sys.argv[1]); P2 = sys.argv[2] if len(sys.argv) > 2 else 'p2.mp4'; P3 = sys.argv[3] if len(sys.argv) > 3 else 'p3.mp4'; INTRO = sys.argv[4] if len(sys.argv) > 4 and sys.argv[4] != '-' else None
import json
TR = json.load(open(sys.argv[5])) if len(sys.argv) > 5 else {}
FONT = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'
def dur(f): return float(subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', f], capture_output=True, text=True).stdout)
d0 = dur(D + INTRO) if INTRO else 0.0
d1, d2, d3 = dur(D + 'p1.mp4'), dur(D + P2), dur(D + P3)
marks = [(float(a), b) for a, b in (l.split('\t', 1) for l in open(D + P2 + '.marks').read().splitlines() if l.strip())]
caps = [(d0 + 0.6, 'The login screen')] + [(d0 + d1 + m + 0.2, t) for m, t in marks if t != 'End' and not t.startswith('_')] + [(d0 + d1 + d2 + 0.5, 'Screen lock - a PIN, with its own on-screen number pad')]
def esc(t): return t.replace("\\", "\\\\").replace(":", "\\:").replace("'", "’").replace(",", "\\,")
caps = [(a, TR.get(b, b)) for a, b in caps]
from PIL import ImageFont
for a, b in caps:
    assert ImageFont.truetype(FONT, 30).getlength(b) + 28 < 1260, b
dt = []
for i, (t, text) in enumerate(caps):
    end = min(t + 4.0, caps[i + 1][0] - 0.2) if i + 1 < len(caps) else t + 4.0
    dt.append("drawtext=fontfile=%s:text='%s':fontsize=30:fontcolor=white:box=1:boxcolor=black@0.6:boxborderw=14:x=(w-text_w)/2:y=52:enable='between(t,%.2f,%.2f)'" % (FONT, esc(text), t, end))
vf = ("[0:v]fps=30,scale=1280:720,setsar=1,format=yuv420p,drawbox=x=0:y=668:w=130:h=44:color=0x14171f:t=fill,fade=t=out:st=%.2f:d=0.5[v0];"
      "[1:v]fps=30,scale=1280:720,setsar=1,format=yuv420p,fade=t=in:st=0:d=0.5[v1];"
      "[2:v]fps=30,scale=1280:720,setsar=1,format=yuv420p,fade=t=in:st=0:d=0.5[v2];") % (d1 - 0.5)
af = ("[3:a]atrim=0:%.2f,asetpts=N/SR/TB[a0];[1:a]aresample=48000,aformat=channel_layouts=stereo[a1];[4:a]atrim=0:%.2f,asetpts=N/SR/TB[a2];") % (d1, d3)
inputs = ['-i', D + 'p1.mp4', '-i', D + P2, '-i', D + P3, '-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=stereo', '-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=stereo']
if INTRO:
    inputs += ['-i', D + INTRO, '-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=stereo']
    vf += "[5:v]fps=30,scale=1280:720,setsar=1,format=yuv420p[vi];[vi][v0][v1][v2]concat=n=4:v=1:a=0[vc];[vc]%s[v]" % ','.join(dt)
    af += "[6:a]atrim=0:%.2f,asetpts=N/SR/TB[ai];[ai][a0][a1][a2]concat=n=4:v=0:a=1[a]" % d0
else:
    vf += "[v0][v1][v2]concat=n=3:v=1:a=0[vc];[vc]%s[v]" % ','.join(dt)
    af += "[a0][a1][a2]concat=n=3:v=0:a=1[a]"
cmd = ['ffmpeg', '-y', '-loglevel', 'error', *inputs,
       '-filter_complex', vf + ';' + af, '-map', '[v]', '-map', '[a]', '-c:v', 'libx264', '-crf', '20', '-preset', 'medium', '-pix_fmt', 'yuv420p',
       '-c:a', 'aac', '-b:a', '160k', '-movflags', '+faststart', OUT]
print(d0, d1, d2, d3, len(caps), 'captions')
subprocess.run(cmd, check=True)
