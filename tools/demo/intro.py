#!/usr/bin/env python3
"""The introduction card: dark background, lines that fade in one after another. usage: intro.py OUT.mp4 [et]"""
import subprocess, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from demolib import W
OUT = W(sys.argv[1])
FONT = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'; FONT2 = '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'
D = 24.0
# (start s, y, size, colour, bold, text)
L = [(0.8, 190, 40, 'white', 1, 'I wondered whether Claude could build'),
     (0.8, 250, 40, 'white', 1, 'a simple, lightweight GUI for my Ubuntu server'),
     (3.6, 310, 40, '0x7fd1ff', 1, 'without any X11.'),
     (8.6, 420, 30, 'white', 1, 'This is the result: MellaGUI.'),
     (11.0, 470, 24, '0xcfd6e4', 0, 'A Wayland compositor and a whole desktop, written from scratch in C.'),
     (13.6, 510, 24, '0xcfd6e4', 0, 'No libwayland, no X11, no toolkit - one process, one thread.'),
     (16.4, 550, 24, '0xcfd6e4', 0, 'Everything that follows was recorded from the real compositor, running headless.'),
     (19.4, 640, 20, '0x8d97aa', 0, 'The cameras, the smart home and the server in this demo are stand-ins.')]
if len(sys.argv) > 2 and sys.argv[2] == 'et':
    L = [(0.8, 190, 40, 'white', 1, 'Mõtlesin, kas Claude suudaks ehitada minu Ubuntu serverile'),
         (0.8, 250, 40, 'white', 1, 'lihtsa ja vähe ressursse kasutava graafilise kasutajaliidese'),
         (3.6, 310, 40, '0x7fd1ff', 1, 'ilma igasuguse X11-ta.'),
         (8.6, 420, 30, 'white', 1, 'Tulemus on MellaGUI.'),
         (11.0, 470, 24, '0xcfd6e4', 0, 'Waylandi kompositor ja terve töölaud, kirjutatud nullist C-keeles.'),
         (13.6, 510, 24, '0xcfd6e4', 0, 'Ilma libwaylandi, X11 ja valmis kasutajaliidese teekideta – üks protsess, üks lõim.'),
         (16.4, 550, 24, '0xcfd6e4', 0, 'Kõik, mis järgneb, on salvestatud päris kompositorist, mis töötab ilma ekraanita (headless).'),
         (19.4, 640, 20, '0x8d97aa', 0, 'Selle demo kaamerad, nutikodu ja server on simuleeritud.')]
from PIL import ImageFont
L2 = []
for st, y, sz, col, bold, txt in L:                       # every line fits in 1280 - 2 * 40 px
    while ImageFont.truetype(FONT if bold else FONT2, sz).getlength(txt) > 1200: sz -= 1
    L2.append((st, y, sz, col, bold, txt))
m = min(l[2] for l in L2[:3]); L = [(a, b, m if i < 3 else c, d, e, f) for i, (a, b, c, d, e, f) in enumerate(L2)]
print([l[2] for l in L])
def esc(t): return t.replace("\\", "\\\\").replace(":", "\\:").replace("'", "’").replace(",", "\\,")
vf = ["format=yuv420p"]
for st, y, sz, col, bold, txt in L:
    vf.append("drawtext=fontfile=%s:text='%s':fontsize=%d:fontcolor=%s:x=(w-text_w)/2:y=%d:alpha='min(1\\,max(0\\,(t-%.2f)/0.9))'" % (FONT if bold else FONT2, esc(txt), sz, col, y, st))
vf.append("fade=t=in:st=0:d=0.6,fade=t=out:st=%.2f:d=0.7" % (D - 0.7))
subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'lavfi', '-i', 'color=c=0x0f131b:s=1280x720:r=30:d=%.1f' % D, '-vf', ','.join(vf),
                '-c:v', 'libx264', '-crf', '18', '-pix_fmt', 'yuv420p', OUT], check=True)
print('saved', OUT)
