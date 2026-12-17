#!/usr/bin/env python3
"""The video of Tom da Cat ("GUI for kids"): every scene in a headless session of its own, recorded by mellagui-record, then joined with captions.
usage: tom.py                 all scenes, then join (English and Estonian captions)
       tom.py join en|et      only one language (the two may run at once)
       tom.py SCENE...        only these scenes again (names below)
       tom.py join            only join
Sound goes to a null sink of this run's own ($TOM_SINK, default mgdemo), made and removed here, so several runs with different sinks may
record at once (then join afterwards). The mail, the camera and the smart home are stand-ins."""
import array, math, os, random, re, shutil, signal, subprocess, sys, time, wave
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from concurrent.futures import ThreadPoolExecutor
from demolib import *

FW, FH = 1280, 720
SINK = os.environ.get('TOM_SINK') or 'mgdemo'
FONT = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'
FONT2 = '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'


class Scene(Session):
    """A desktop with a cat; `env` goes to the compositor, so to the cats it starts."""

    def __init__(self, name, date='07-01', weather='none', env=None, music=False):
        self.name = name
        stage = os.path.join(WORK, 'tom-stage')
        os.makedirs(stage, exist_ok=True)
        self.dumpf, self.treef, self.smartf = (os.path.join(stage, name + e) for e in ('.cat', '.tree', '.smart'))
        for f in (self.dumpf, self.treef):
            if os.path.exists(f): os.remove(f)
        fake = os.path.join(stage, name + '.sh')
        open(fake, 'w').write('#!/bin/sh\ncase "$1" in\n  --feeder) cat "$FAKE_SMART.feeder";;\n  --vacuum) cat "$FAKE_SMART.vacuum";;\n  *) echo idle;;\nesac\n')
        os.chmod(fake, 0o755)
        add = dict(MELLAGUI_TOM_DUMP=self.dumpf, MELLAGUI_TREE_DUMP=self.treef, MELLAGUI_TOM_DATE=date, MELLAGUI_SMART_BIN=fake, FAKE_SMART=self.smartf,
                   MELLAGUI_TOM_FEEDER_S='1', MELLAGUI_TOM_VACUUM_S='1', MELLAGUI_TOM_SOUND='none', MELLAGUI_PACTL='/bin/false',
                   MELLAGUI_ASOUND_DIR=stage + '/nothing', MELLAGUI_POWER_ROOT=stage + '/nothing', **(env or {}))
        if weather: add['MELLAGUI_TOM_WEATHER'] = weather
        if music:                       # he listens to the video's own sink; a made-up sound card says when
            self.card = stage + '/asound-' + name + '/card0/pcm0p/sub0'
            shutil.rmtree(stage + '/asound-' + name, ignore_errors=True)
            add.update(MELLAGUI_TOM_SOUND='pulse:%s.monitor' % SINK, MELLAGUI_ASOUND_DIR=stage + '/asound-' + name, MELLAGUI_TOM_SENSE_MS='200')
        self.smart('feeder', 'standby 0'); self.smart('vacuum', 'idle')
        old = dict(os.environ)
        os.environ.update(add)
        try:
            super().__init__(FW, FH, name='tm-' + name, sound=True, sink=SINK)
        finally:
            os.environ.clear(); os.environ.update(old)
        self.pos = (640, 360)
        self.rec = None

    def smart(self, kind, line):
        open(self.smartf + '.new', 'w').write(line + '\n')
        os.rename(self.smartf + '.new', self.smartf + '.' + kind)

    # ---- what the cat and the tree say
    def said(self, path=None):
        try: return dict(f.split('=', 1) for f in open(path or self.dumpf).read().split() if '=' in f)
        except OSError: return {}

    def until(self, f, secs=20.0, what=''):
        end = time.time() + secs
        while time.time() < end:
            v = f()
            if v: return v
            time.sleep(0.1)
        print('   (%s: did not happen: %s)' % (self.name, what), file=sys.stderr)
        return None

    def state(self, *names, secs=20.0):
        return self.until(lambda: self.said().get('state') in names, secs, 'state ' + '/'.join(names))

    def apps(self, app): return [w for w in self.wins() if w['app_id'] == app]
    def cat(self):
        c = self.apps('mellagui.tom')
        return c[0] if c else None

    def arrive(self):
        self.ctl.cmd('settings tom 1')
        self.until(self.cat, 20, 'the cat')

    def record(self):
        self.ctl.abs(*self.pos)
        self.rec = subprocess.Popen([ROOT + '/build/mellagui-record', '--start', '--fps', '30', '--sound', 'system', '--duration', '200', '--name', 'r.mp4'],
                                    env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.rec.stdout.readline(); self.t0 = time.time()

    def say(self, en, et):
        self.mark((en, et)); print('%6.1f  %-10s %s' % (self.marks[-1][0], self.name, en), file=sys.stderr, flush=True)

    def finish(self):
        self.rec.send_signal(signal.SIGINT); self.rec.wait(60); self.rec = None
        got = os.listdir(self.tmp + '/rec')
        shutil.copy(os.path.join(self.tmp, 'rec', got[0]), W('tom-%s.mp4' % self.name))
        open(W('tom-%s.marks' % self.name), 'w').write(''.join('%.1f\t%s\t%s\n' % (t, en, et) for t, (en, et) in self.marks))

    def close(self):
        if self.rec and self.rec.poll() is None:
            self.rec.send_signal(signal.SIGINT)
            try: self.rec.wait(30)
            except Exception: self.rec.kill()
        try: self.ctl.cmd('settings tom 0'); time.sleep(0.5)
        except Exception: pass
        super().close()

    # ---- hands
    def stroke(self):
        for _ in range(3):
            t = self.cat(); self.move(t['x'] + 120, t['y'] + 135, 0.7)
            for k in range(10): self.move(t['x'] + 120 + (-32 if k % 2 == 0 else 32), t['y'] + 135, 0.22)
            if self.said().get('purr') == '1': break
            time.sleep(0.5)

    def take_tail(self):
        for _ in range(12):
            t, rects = self.cat(), self.said().get('tail', '-')
            if rects == '-': time.sleep(0.3); continue
            x, y, w, h = max((tuple(int(v) for v in r.split(',')) for r in rects.split(';')), key=lambda r: r[2] * r[3])
            self.move(t['x'] + x + w // 2, t['y'] + y + h // 2, 0.25)
            self.ctl.button(272, True)
            if self.until(lambda: self.said().get('by_tail') == '1' and self.said().get('held') == '1', 0.8, 'tail'): return True
            self.ctl.button(272, False); time.sleep(0.6)
        return False

    def menu(self, label):
        """Right click on the cat, then the entry whose text begins with `label`."""
        for _ in range(12):
            t = self.cat()
            for dy in (135, 120, 150, 105):
                self.click(t['x'] + 120, t['y'] + dy, sec=0.5, code=273)
                lines = self.ctl.cmd('dockmenu')
                if any('owner=5' in l for l in lines):
                    time.sleep(1.4)
                    e = next(l for l in lines if l.startswith('entry ') and '"' + label in l)
                    v = dict(p.split('=') for p in e.split('"')[2].split())
                    self.click(int(v['x']) + int(v['w']) // 2, int(v['y']) + int(v['h']) // 2, sec=0.9)
                    return True
            time.sleep(0.5)
        print('   (%s: no menu)' % self.name, file=sys.stderr)
        return False

    def window(self, prog, app, x, y, *args):
        """A program's window with its title bar dragged to (x, y)."""
        self.start(prog, *args); w = self.win(app); time.sleep(1.0); w = self.win(app)
        self.drag(w['x'] + 60, w['y'] - 14, x + 60, y - 14, 0.6)
        return self.win(app)

    def click_sign(self, done):
        end = time.time() + 20
        while time.time() < end and not done():
            d, w = self.said(), self.cat()
            x, y, ew, eh = (int(v) for v in d.get('env', '0,0,0,0').split(','))
            if ew:
                self.click(w['x'] + x + ew // 2, w['y'] + y + eh // 2, sec=0.5); time.sleep(0.5)
            else:
                time.sleep(0.2)


# the tests' little mail server, with one letter of our own as number 101
IMAP = """import sys; sys.path.insert(0, %r)
import fake_imap as f
def letter(frm, subject, text): return f.msg(frm, 'kid@example.com', subject, text)
box = f.BOX['INBOX']; del box[:]
for uid, m in ((100, letter('Dad <dad@example.com>', 'Feed the cat', 'Do not forget Tom!\\r\\n')),
               (101, letter('Grandma <grandma@example.com>', 'The cookies are ready!', 'Hello sweetheart,\\r\\n\\r\\nThe cookies are ready. Come on Sunday and bring a big smile.\\r\\nAnd a scratch behind the ear for Tom!\\r\\n\\r\\nLove, Grandma\\r\\n'))):
    m = f.re.sub(rb'Date: [^\\r]*', b'Date: Thu, 17 Dec 2026 09:00:00 +0200', m) if hasattr(f, 're') else m
    box.append(dict(raw=m, flags=set(), uid=uid, date='17-Dec-2026 09:00:00 +0200'))
f.NEXT['INBOX'] = 102
srv = f.S(('127.0.0.1', 0), f.H); open(sys.argv[1], 'w').write(str(srv.server_address[1])); srv.serve_forever()
"""


def tune(path, seconds=24, bpm=128):
    """A little tune of our own: a kick on every beat and a bouncing melody."""
    rate, beat = 48000, 60.0 / bpm
    notes = [523, 659, 784, 659, 587, 698, 880, 698]
    out = array.array('h')
    for i in range(int(rate * seconds)):
        t = i / rate; in_beat = math.fmod(t, beat); half = math.fmod(t, beat / 2)
        kick = math.sin(2 * math.pi * (55 * in_beat + 3 * (1 - math.exp(-in_beat * 30)))) * math.exp(-in_beat * 14) * 0.7
        f = notes[int(t / (beat / 2)) % len(notes)]
        lead = math.sin(2 * math.pi * f * t) * math.exp(-half * 12) * 0.18
        v = int(max(-1, min(1, kick + lead)) * 26000)
        out.append(v); out.append(v)
    with wave.open(path, 'wb') as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(rate); w.writeframes(out.tobytes())


# ---------------------------------------------------------------- the scenes
def sc_hello(s):
    make_files(s); s.arrive(); time.sleep(0.5); s.record()
    s.say('This is Tom. He lives on your desktop.', 'See on Tom. Ta elab sinu töölaual.')
    s.state('sit', secs=15); time.sleep(3)
    s.say('Stroke him - and he purrs', 'Tee talle pai – ja ta nurrub')
    s.stroke(); time.sleep(3.5)
    s.say('Pick him up by the scruff', 'Võta ta turjast sülle')
    t = s.cat(); s.move(t['x'] + 120, t['y'] + 135, 0.6); s.ctl.button(272, True); time.sleep(0.6)
    s.move(420, 320, 1.3); s.move(820, 240, 1.2); time.sleep(0.4); s.move(600, 280, 0.9); time.sleep(0.8); s.ctl.button(272, False)
    time.sleep(3.5)


def sc_menu(s):
    make_files(s); s.arrive(); s.state('sit'); s.record()
    s.say('Right-click Tom: his own menu', 'Paremklõps Tomil: tema oma menüü')
    s.menu('Another cat'); time.sleep(1.0)
    s.say('One cat is good. Two cats are better.', 'Üks kass on hea. Kaks on parem.')
    s.until(lambda: len(s.apps('mellagui.tom')) == 2, 10, 'second cat'); s.move(640, 300, 0.6); time.sleep(7)


def sc_climb(s):
    make_files(s); s.arrive(); s.record()
    s.say('Open a window - Tom will climb it', 'Ava aken – Tom ronib selle otsa')
    s.window('mellagui-calc', 'mellagui.calc', 760, 380); s.move(200, 150, 0.6)
    s.until(lambda: s.cat() and s.cat()['y'] < 340, 60, 'climbed'); time.sleep(6)
    s.say('...and ride along when you move it', '...ja sõidab kaasa, kui akent liigutad')
    w = s.win('mellagui.calc'); s.drag(w['x'] + 60, w['y'] - 14, 330, w['y'] - 34, 2.2); time.sleep(1.0)
    s.drag(330, w['y'] - 34, 700, w['y'] - 14, 2.0); time.sleep(3)


def sc_mice(s):
    s.arrive(); s.state('sit'); s.record()
    s.say('Start the mouse hunt', 'Alusta hiirejahti')
    s.menu('2 mice'); time.sleep(0.6); s.menu('Start the mouse hunt'); s.move(1100, 200, 0.6)
    s.until(lambda: s.apps('mellagui.mouse'), 20, 'mice')
    s.say('Mice come out of their hole. Tom is ready!', 'Hiired tulevad urust välja. Tom on valmis!')
    time.sleep(13)
    s.say('Who wins today?', 'Kes täna võidab?')
    time.sleep(10)


def sc_bowl(s):
    s.arrive(); s.until(lambda: s.apps('mellagui.bowl'), 40, 'bowl'); s.state('sit'); s.record()
    s.say('Lunch time! Bring out the food bowl', 'Lõuna aeg! Too toidukauss välja')
    s.menu('Food bowl'); time.sleep(1.5)
    s.say('A click fills it', 'Üks klõps täidab selle')
    w = s.apps('mellagui.bowl')[0]; s.click(w['x'] + 56, w['y'] + 60, sec=0.8); s.move(900, 300, 0.6)
    s.state('eat', secs=40); time.sleep(10)


def sc_mail(s):
    # a letter in a stand-in mail server
    d = s.tmp + '/mail'; os.makedirs(d + '/in'); pf = d + '/port'
    open(d + '/imap.py', 'w').write(IMAP % (ROOT + '/tests'))
    s.spawn([sys.executable, '-I', d + '/imap.py', pf], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    s.env.setdefault('XDG_CONFIG_HOME', s.tmp + '/config'); os.makedirs(s.env['XDG_CONFIG_HOME'] + '/mellagui', exist_ok=True)
    end = time.time() + 5
    while not (os.path.exists(pf) and open(pf).read().strip()) and time.time() < end: time.sleep(0.05)
    open(s.env['XDG_CONFIG_HOME'] + '/mellagui/mail.conf', 'w').write('host=127.0.0.1\nport=%s\nsecurity=plain\nuser=test\npass-cmd=echo secret\nnotify=no\n' % open(pf).read().strip())
    s.arrive(); s.state('sit'); s.record()
    s.say('New mail? Tom brings it to you', 'Uus kiri? Tom toob selle sulle')
    time.sleep(1.0)
    s.start('mellagui-notify', '-t', '5', '-a', 'mail/0/101', 'New mail from Grandma', 'The cookies are ready!')
    s.until(lambda: s.said().get('mail') == '1', 10, 'letter'); time.sleep(7)
    s.say('Click the envelope to open it', 'Klõpsa ümbrikul ja kiri avaneb')
    s.state('sit', secs=30); time.sleep(0.8)
    s.click_sign(lambda: s.said().get('mail') == '0'); time.sleep(5)


def sc_cctv(s):
    make_cameras(s); s.env['MELLAGUI_CCTV_NO_WATCH'] = '1'
    # the camera's program is started by the compositor: its settings are where it looks by itself
    os.makedirs(s.tmp + '/config/mellagui', exist_ok=True); shutil.copy(s.env['MELLAGUI_CCTV_CONF'], s.tmp + '/config/mellagui/cctv.conf')
    s.arrive(); s.state('sit'); s.record()
    s.say('Something moves in the garden!', 'Aias liigub miski!')
    time.sleep(1.0)
    s.start('mellagui-notify', '-t', '5', 'Camera Garden', 'Something is moving', MELLAGUI_NOTIFY_ACTION='cctv/Garden')
    s.until(lambda: s.said().get('mood') == '1', 10, 'watch')
    s.say('Tom goes to keep watch', 'Tom läheb valvesse')
    s.until(lambda: s.said().get('state') == 'sit' and s.said().get('env', '0,0,0,0') != '0,0,0,0', 40, 'sign'); time.sleep(3)
    s.say('Click the camera sign and take a look', 'Klõpsa kaameramärgil ja vaata ise')
    s.click_sign(lambda: s.apps('mellagui.cctv')); time.sleep(8)


def sc_vacuum(s):
    make_files(s); s.arrive(); s.window('mellagui-calc', 'mellagui.calc', 520, 400); s.state('sit'); s.record()
    s.say('Oh no - the robot vacuum!', 'Oi ei – robottolmuimeja!')
    time.sleep(1.0); s.smart('vacuum', 'running'); s.move(200, 200, 0.6)
    s.until(lambda: s.cat()['y'] < 340, 40, 'up'); time.sleep(5)
    s.say('It is gone. Phew.', 'Läinud. Uhh.')
    s.smart('vacuum', 'idle'); time.sleep(6)


def wet(s, app='mellagui.calc'):
    s.window('mellagui-calc', app, 820, 330); s.move(200, 160, 0.5)


def sc_rain(s):
    make_files(s); s.arrive(); wet(s); s.state('sit'); s.record()
    s.say('It is raining - Tom takes his umbrella', 'Vihma sajab – Tom võtab vihmavarju')
    time.sleep(12)
    s.say('Water on the windows, puddles below', 'Akendel voolab vesi, all on loigud')
    time.sleep(9)
    s.state('sit', 'go', secs=30)
    if s.take_tail():
        s.say('Held by the tail: upside down, umbrella and all', 'Sabast kinni: tagurpidi, vihmavari kaasas')
        s.move(640, 190, 1.0); time.sleep(5)
        s.say('The umbrella fills up with rain...', 'Vihmavari saab vett täis...')
        s.move(470, 200, 0.7); s.move(800, 200, 0.9); time.sleep(8)
        s.say('...SPLASH!', '...LARTS!')
        s.ctl.button(272, False); time.sleep(5)


def sc_sleet(s):
    make_files(s); s.arrive(); wet(s); s.state('sit'); s.record()
    s.say('Sleet: half rain, half snow, all slippery', 'Lörts: pooleks vihm ja lumi, kõik on libe')
    time.sleep(14)


def sc_snow(s):
    make_files(s); s.arrive(); wet(s); s.record()
    s.say('Snow! It settles on windows and on the floor', 'Lumi! See koguneb akendele ja maha')
    time.sleep(14)
    s.say('...and on Tom', '...ja ka Tomile')
    s.state('sit', secs=25); time.sleep(12)


def sc_xmas(s):
    s.arrive(); s.until(lambda: s.apps('mellagui.tree'), 40, 'tree'); time.sleep(1.5); s.record()
    s.say('Christmas time: Tom has a tree', 'Jõuluaeg: Tomil on kuusk')
    time.sleep(7)
    s.say('Click the tree - presents!', 'Klõpsa kuusel – kingitused!')
    t = s.apps('mellagui.tree')[0]
    s.click(t['x'] + 112, t['y'] + 45, sec=0.8)
    s.until(lambda: s.said(s.treef).get('parcels') == '1', 8, 'parcels'); time.sleep(2)
    s.say('What is inside?', 'Mis seal sees on?')
    for x in (120, 83):
        s.click(t['x'] + x, t['y'] + 205, sec=0.7); time.sleep(3.5)
    s.click(t['x'] + 112, t['y'] + 45, sec=0.7); time.sleep(1.5)
    s.say('A special present: a golden fish', 'Eriline kingitus: kuldkala')
    s.click(t['x'] + 34, t['y'] + 200, sec=0.8); s.move(500, 300, 0.7); time.sleep(5)
    s.say('The box is even better than the present', 'Karp on kingitusest veel parem')
    s.until(lambda: s.said().get('boxed') == '1', 60, 'box'); time.sleep(6)


def sc_disco(s):
    s.arrive(); s.state('sit'); s.record()
    s.say('Disco night!', 'Diskoõhtu!')
    s.start('mellagui-disco'); s.move(1150, 400, 0.6)
    s.until(lambda: s.said().get('state') in ('ball', 'spot'), 30, 'ball'); time.sleep(14)


def sc_dance(s):
    tune(s.tmp + '/tune.wav')
    os.makedirs(s.card, exist_ok=True)
    s.arrive(); s.state('sit'); s.record()
    s.say('Music! Tom dances to the beat', 'Muusika! Tom tantsib takti järgi')
    open(s.card + '/status', 'w').write('state: RUNNING\n')
    s.spawn(['paplay', '--device=' + SINK, s.tmp + '/tune.wav'])
    s.move(1150, 250, 0.5); s.state('dance', secs=20); time.sleep(11)


def sc_saver(s):
    s.record()
    s.start('mellagui-matrix', '--seed', '1', '--at', '0')
    s.say('At night: Tom and Filip the turtle in the screensaver', 'Öösel: Tom ja kilpkonn Filip ekraanisäästjas')
    time.sleep(15)


def sc_lap(s):
    make_files(s); s.arrive()
    s.window('mellagui-files', 'mellagui.files', 250, 170, s.home); s.state('sit'); s.record()
    s.say('Worked too long? Tom lies on your window', 'Liiga kaua tööd teinud? Tom heidab su aknale')
    time.sleep(1.5); s.menu('Lie on my window'); s.move(1150, 200, 0.6); time.sleep(13)


SCENES = [('hello', sc_hello, {}), ('menu', sc_menu, {}), ('climb', sc_climb, dict(env={'MELLAGUI_TOM_CLIMB': '1'})), ('mice', sc_mice, {}),
          ('bowl', sc_bowl, {}), ('mail', sc_mail, {}), ('cctv', sc_cctv, {}), ('vacuum', sc_vacuum, {}), ('lap', sc_lap, {}),
          ('rain', sc_rain, dict(weather='rain,3')), ('sleet', sc_sleet, dict(weather='sleet')), ('snow', sc_snow, dict(weather='snow,3')),
          ('disco', sc_disco, dict(env={'MELLAGUI_TOM_BALL': 'hang'})), ('dance', sc_dance, dict(music=True)), ('saver', sc_saver, {}), ('xmas', sc_xmas, dict(date='12-24', env={'MELLAGUI_TOM_TREE': '1'}))]


def run(names):
    have = subprocess.run(['pactl', 'list', 'short', 'sinks'], capture_output=True, text=True).stdout
    if '\t%s\t' % SINK in have: sys.exit('a sink %s is already there' % SINK)
    mod = subprocess.run(['pactl', 'load-module', 'module-null-sink', 'sink_name=' + SINK, 'sink_properties=device.description=' + SINK],
                         capture_output=True, text=True, check=True).stdout.strip()
    try:
        time.sleep(0.5)
        for name, f, kw in SCENES:
            if name not in names: continue
            s = None
            try:
                s = Scene(name, **kw); time.sleep(1.0); f(s); s.finish()
            except Exception as e:
                print('!! scene %s failed: %r' % (name, e), file=sys.stderr)
            finally:
                if s: s.close()
    finally:
        subprocess.run(['pactl', 'unload-module', mod])


def esc(t): return t.replace('\\', '\\\\').replace(':', '\\:').replace("'", '’').replace(',', '\\,').replace('%', '\\%')


def draw(text, size, y, bold=True, colour='white', extra=''):
    return "drawtext=fontfile=%s:text='%s':fontsize=%d:fontcolor=%s:x=(w-text_w)/2:y=%d%s" % (FONT if bold else FONT2, esc(text), size, colour, y, extra)


def encode(*a):                 # (demolib's ff gives up after a minute: a long scene encoded beside others takes more)
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', *a], check=True, timeout=600)


def card(out, seconds, lines):
    vf = ['format=yuv420p']
    for i, (text, size, y, colour) in enumerate(lines):
        vf.append(draw(text, size, y, i == 0, colour, ":alpha='min(1\\,max(0\\,(t-%.2f)/0.7))'" % (0.3 + i * 0.8)))
    vf.append('fade=t=in:st=0:d=0.5,fade=t=out:st=%.2f:d=0.6' % (seconds - 0.6))
    ff('-f', 'lavfi', '-i', 'color=c=0x16223a:s=1280x720:r=30:d=%.1f' % seconds, '-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=stereo', '-vf', ','.join(vf),
       '-t', str(seconds), '-c:v', 'libx264', '-crf', '18', '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-ar', '48000', '-ac', '2', out)


def dur(f): return float(subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=duration', '-of', 'csv=p=0', f], capture_output=True, text=True).stdout)


def join(langs=('en', 'et')):
    for li, lang in ((('en', 'et').index(l), l) for l in langs):
        card(W('tom-title-card-%s.mp4' % lang), 6.0, [('GUI for kids', 96, 230, '0xffd166'),
                                       (('A desktop with a cat in it', 'Töölaud, kus elab kass')[li], 36, 380, 'white'),
                                       (('Starring: Tom da Cat', 'Peaosas: Tom da Cat')[li], 26, 450, '0xaab6cc')])
        card(W('tom-end-card-%s.mp4' % lang), 5.0, [(('Bye-bye!', 'Head aega!')[li], 80, 260, '0xffd166'),
                                     ('MellaGUI', 36, 390, 'white'),
                                     (('Mail, camera and smart home in this video are stand-ins', 'Post, kaamera ja nutikodu on selles videos simuleeritud')[li], 20, 640, '0x8d97aa')])
        parts, jobs = [], []
        for name, _, _ in SCENES:
            src, marks = W('tom-%s.mp4' % name), W('tom-%s.marks' % name)
            if not os.path.exists(src): print('missing scene', name, file=sys.stderr); continue
            d = dur(src); m = [l.split('\t') for l in open(marks).read().splitlines() if l]
            vf = ['fps=30,scale=1280:720,setsar=1,format=yuv420p']
            for i, (t, *texts) in enumerate(m):
                a = float(t) + 0.2
                b = min(a + 4.5, float(m[i + 1][0]) if i + 1 < len(m) else d)
                vf.append(draw(texts[li], 32, 56, extra=":box=1:boxcolor=black@0.6:boxborderw=14:enable='between(t,%.2f,%.2f)'" % (a, b)))
            vf.append('fade=t=in:st=0:d=0.35,fade=t=out:st=%.2f:d=0.35' % max(0, d - 0.35))
            out = W('tom-%s-%s.mp4' % (name, lang))
            silent = 'audio' not in subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'stream=codec_type', '-of', 'csv=p=0', src], capture_output=True, text=True).stdout
            extra = ['-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=stereo'] if silent else []
            jobs.append(('-i', src, *extra, '-filter_complex', '[0:v]%s[v];[%s]aresample=48000,aformat=channel_layouts=stereo,apad[a]' % (','.join(vf), '1:a' if silent else '0:a'),
               '-map', '[v]', '-map', '[a]', '-t', '%.3f' % d, '-c:v', 'libx264', '-crf', '20', '-preset', 'fast', '-c:a', 'aac', '-b:a', '160k', out))
            parts.append(out)
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(lambda a: encode(*a), jobs))
        lst = W('tom-list-%s.txt' % lang)
        open(lst, 'w').write(''.join("file '%s'\n" % p for p in [W('tom-title-card-%s.mp4' % lang), *parts, W('tom-end-card-%s.mp4' % lang)]))
        out = W('gui-for-kids-%s.mp4' % lang)
        ff('-f', 'concat', '-safe', '0', '-i', lst, '-c', 'copy', '-movflags', '+faststart', out)
        print('saved', out, '%.0f s' % dur(out))


if __name__ == '__main__':
    args = sys.argv[1:]
    if args[:1] == ['join']:
        join(args[1:] or ('en', 'et'))
        sys.exit()
    run([a for a in args if a != '--no-join'] or [n for n, _, _ in SCENES])
    if '--no-join' not in args:
        join()
