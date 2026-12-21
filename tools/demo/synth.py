#!/usr/bin/env python3
"""The demo clip of mellagui-synth: every scene in a headless session of its own, recorded by mellagui-record (with the synth's real sound), then joined
with captions in English and Estonian.
usage: synth.py                 all scenes, then join
       synth.py join [en|et]    only join
       synth.py SCENE...        only these scenes again (play lab learn write record)
       synth.py --shots SCENE   no recording: a picture at every caption, to look at (build/demo/synth-shots/)
Sound goes to a null sink of this run's own ($SYNTH_SINK, default mgdemo_synth), made and removed here: nothing is heard from the speakers."""
import os, re, shutil, signal, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from concurrent.futures import ThreadPoolExecutor
from demolib import *

FW, FH = 1280, 720
SINK = os.environ.get('SYNTH_SINK') or 'mgdemo_synth'
FONT = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'
FONT2 = '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'
B = dict(REVERB=0, DOWN=1, UP=2, KNOB=3, PREV=4, NEXT=5, SONG=6, LISTEN=7, WAIT=8, PLAY=9, START=10, RESTART=11, HANDS=12, TEMPO=13, LOOP=14, CLICK=15,
         STAFF=16, LAB=17, WRITE=18, HELP=19, WORDS=20, CAT=21, ROW=21 + 18, BAND=47)     # (the program's enum: B_CAT is the first of 18 sound groups, B_ROW the first of 8 list rows)
SHOTS = False


class Scene(Session):
    def __init__(self, name):
        self.name = name
        self.dumpf = None
        conf = W('synth-demo.conf')                 # no dock: it would cover the keys
        open(conf, 'w').write('[dock]\nenabled = false\n')
        super().__init__(FW, FH, name='sy-' + name, sound=True, sink=SINK, extra=('--config', conf))
        self.dumpf = self.tmp + '/dump.txt'
        self.songs = self.tmp + '/songs'
        os.makedirs(self.songs, exist_ok=True)
        os.makedirs(self.tmp + '/config/mellagui', exist_ok=True)
        open(self.tmp + '/config/mellagui/synth.conf', 'w').write('writer_rows = 5\n')
        self.prog = self.start('mellagui-synth', MELLAGUI_SYNTH_DUMP=self.dumpf, MELLAGUI_SYNTH_SONGS=self.songs)
        self.w = None
        for _ in range(100):
            time.sleep(0.1)
            try:
                self.w = self.win('mellagui.synth', 1)
                break
            except RuntimeError:
                pass
        time.sleep(1.0)
        self.w = self.win('mellagui.synth')
        self.pos = (640, 360)
        self.rec = None
        self.shot_n = 0

    # ---- the program's own picture of itself
    def d(self):
        try: self.ctl.sync()
        except Exception: pass
        for _ in range(20):
            try:
                lines = open(self.dumpf).read().splitlines()
                if lines and lines[-1] != '' or lines:
                    out = {}
                    for l in lines:
                        k, _, v = l.partition(' ')
                        out.setdefault(k, []).append(v)
                    if 'state' in out:
                        return out
            except OSError:
                pass
            time.sleep(0.05)
        return {}

    def nums(self, name, idx=0):
        return [int(v) for v in re.findall(r'-?\d+', self.d()[name][idx].split('=')[0] if '=' in self.d()[name][idx] and False else self.d()[name][idx])]

    def field(self, line, key):
        m = re.search(r'\b%s=(-?\d+)' % key, ' '.join(self.d().get(line, [''])))
        return int(m[1]) if m else None

    MAIN = ('wbegin', 'wback', 'wplay', 'wrec', 'wend', 'wforward', 'wsnap')      # (the transport is in the main window, the rest on the card)

    def card_delta(self, dd):
        """The card is a window of its own that the compositor moves: how far it is from where the program's dump puts it."""
        for w in self.wins():
            if w['app_id'] == 'mellagui.synth.panel' and 'wcard' in dd:
                cx, cy = (int(v) for v in dd['wcard'][0].split()[:2])
                return w['x'] + 1 - (self.w['x'] + cx), w['y'] + 1 - (self.w['y'] + cy)
        return 0, 0

    def at(self, name):
        dd = self.d()
        x, y = (int(v) for v in dd[name][0].split()[:2])
        dx, dy = (0, 0) if name in self.MAIN or name == 'wline' or name == 'wstaff' else self.card_delta(dd)
        return self.w['x'] + x + dx, self.w['y'] + y + dy

    def button(self, i, sec=0.6):
        x, y = self.at_button(i)
        self.click(x, y, sec)
        time.sleep(0.25)

    def at_button(self, i):
        for l in self.d()['button']:
            p = l.split()
            if int(p[0]) == i:
                return self.w['x'] + int(p[1]), self.w['y'] + int(p[2])
        raise KeyError(i)

    def keypos(self, note):
        for l in self.d()['key']:
            p = l.split()
            if int(p[0]) == note:
                return self.w['x'] + int(p[1]), self.w['y'] + int(p[2]) - 30

    def ctrl(self, name, sec=0.5, hover=0.0):
        """Click a control of the writer's card (the card is scrolled to it first)."""
        for _ in range(12):
            dd = self.d()
            card = [int(v) for v in dd['wcard'][0].split()[:4]]
            y = int(dd[name][0].split()[1])
            if card[1] + 38 <= y < card[1] + card[3] - 38 or name in ('wbegin', 'wplay', 'wrec', 'wend', 'wback', 'wforward'):
                break
            bar = [int(v) for v in dd['wbar'][0].split()[:4]]
            ddx, ddy = self.card_delta(dd)
            self.click(self.w['x'] + bar[0] + ddx, self.w['y'] + ddy + (bar[1] + bar[3] - 2 if y >= card[1] + 38 else bar[1] + 1), 0.15)
            time.sleep(0.15)
        x, y = self.at(name)
        self.move(x, y, sec)
        if hover:
            time.sleep(hover)
        self.click(x, y, 0.05)
        time.sleep(0.2)

    def keys(self, text, gap=0.28):
        """Computer keys: a letter is a note, a space a pause."""
        for ch in text:
            if ch == ' ':
                time.sleep(gap)
            else:
                self.ctl.key(KEY[ch], True); time.sleep(gap * 0.55); self.ctl.key(KEY[ch], False); time.sleep(gap * 0.45)

    def go(self):
        """Enter: start or pause the song."""
        self.ctl.tap(28); time.sleep(0.4)

    def nav(self, name, n=1, shift=False):
        code = dict(home=102, end=107, left=105, right=106, esc=1, up=103, down=108)[name]
        if shift: self.ctl.key(KEY_LSHIFT, True)
        for _ in range(n):
            self.ctl.tap(code); time.sleep(0.12)
        if shift: self.ctl.key(KEY_LSHIFT, False)

    def chord(self, text, hold=1.2):
        for ch in text:
            self.ctl.key(KEY[ch], True); time.sleep(0.03)
        time.sleep(hold)
        for ch in text:
            self.ctl.key(KEY[ch], False)

    def open_writer(self):
        """The Write card, dragged down over the keyboard so that the staff stays in sight."""
        self.button(B['WRITE'], 0.7); time.sleep(0.6)
        p = [w for w in self.wins() if w['app_id'] == 'mellagui.synth.panel'][0]
        self.drag(p['x'] + 250, p['y'] + 12, p['x'] + 250, 503 + 12, 0.6)
        time.sleep(0.4)

    # ---- recording
    def record(self):
        self.ctl.abs(*self.pos)
        if SHOTS:
            self.t0 = time.time()
            return
        self.rec = subprocess.Popen([ROOT + '/build/mellagui-record', '--start', '--fps', '30', '--sound', 'system', '--duration', '400', '--name', 'r.mp4'],
                                    env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.rec.stdout.readline(); self.t0 = time.time()

    def say(self, en, et):
        self.mark((en, et))
        print('%6.1f  %-8s %s' % (self.marks[-1][0], self.name, en), file=sys.stderr, flush=True)
        if SHOTS:
            d = W('synth-shots'); os.makedirs(d, exist_ok=True)
            time.sleep(0.4)
            self.shot('%s/%s-%02d.png' % (d, self.name, self.shot_n)); self.shot_n += 1

    def pic(self, tag=''):
        if SHOTS:
            d = W('synth-shots'); os.makedirs(d, exist_ok=True)
            self.shot('%s/%s-%02d%s.png' % (d, self.name, self.shot_n, tag)); self.shot_n += 1

    def finish(self):
        if SHOTS:
            return
        self.rec.send_signal(signal.SIGINT); self.rec.wait(60); self.rec = None
        got = os.listdir(self.tmp + '/rec')
        shutil.copy(os.path.join(self.tmp, 'rec', got[0]), W('synth-%s.mp4' % self.name))
        open(W('synth-%s.marks' % self.name), 'w').write(''.join('%.1f\t%s\t%s\n' % (t, en, et) for t, (en, et) in self.marks))

    def close(self):
        if self.rec and self.rec.poll() is None:
            self.rec.send_signal(signal.SIGINT)
            try: self.rec.wait(30)
            except Exception: self.rec.kill()
        super().close()


# ---------------------------------------------------------------- the scenes
def sc_play(s):
    s.record()
    s.say('A keyboard instrument: play with the computer keys or the mouse', 'Klaviatuurpill: mängi arvuti klahvide või hiirega')
    s.keys('bb nm q wq mn b  bb nm q wq mn b', 0.34)
    time.sleep(0.4)
    s.say('Glissando with the mouse', 'Glissando hiirega')
    a, b = s.keypos(60), s.keypos(84)
    s.move(a[0], a[1], 0.6); s.ctl.button(272, True); s.move(b[0], b[1], 1.2); s.ctl.button(272, False); time.sleep(0.5)
    s.say('Sounds in groups: piano, organ, strings, guitars, brass ...', 'Helid rühmades: klaver, orel, keelpillid, kitarrid, vask ...')
    for g in (0, 2, 5, 3, 8):
        s.button(B['CAT'] + g, 0.5)
        s.keys('zcb', 0.2); s.chord('zcbq', 1.0)
        time.sleep(0.3)
    s.say('Pick any of the 128 General MIDI sounds (a SoundFont gives them voice)', 'Vali ükskõik milline 128 General MIDI heli (SoundFont annab neile hääle)')
    s.button(B['CAT'] + 3, 0.5)
    for r in (1, 3, 5):
        s.button(B['ROW'] + r, 0.4)
        s.keys('bnmq', 0.2)
    s.say('Octaves, volume and reverb', 'Oktavid, helitugevus ja kaja')
    s.button(B['UP'], 0.5); s.keys('zxc', 0.2); s.button(B['UP'], 0.3); s.keys('zxc', 0.2)
    s.button(B['DOWN'], 0.3); s.button(B['DOWN'], 0.3); s.button(B['DOWN'], 0.3)
    s.button(B['REVERB'], 0.5); s.chord('zcb', 1.3); s.button(B['REVERB'], 0.4)
    x, y = s.at_button(B['KNOB'])
    s.move(x, y, 0.5); s.ctl.button(272, True); s.move(x, y + 40, 0.5); s.move(x, y - 30, 0.5); s.ctl.button(272, False)
    s.keys('zxc', 0.2)
    s.say('The sustain pedal is the space bar', 'Sustain-pedaal on tühik')
    s.button(B['CAT'] + 0, 0.4)
    s.ctl.key(KEY[' '], True); s.keys('zcbq', 0.25); time.sleep(1.2); s.ctl.key(KEY[' '], False); time.sleep(1.0)


def sc_lab(s):
    s.record()
    s.say('The Sound Lab: make a sound yourself', 'Helilabor: tee ise heli')
    s.button(B['LAB'], 0.6); time.sleep(0.6)
    s.say('Pick a start from the presets ...', 'Vali alguseks valmis heli ...')
    for n in ('bass', 'sine', 'bass'):
        x, y = s.at(n); s.click(x, y, 0.6); s.keys('zxc', 0.22); time.sleep(0.3)
    s.say('... and turn its knobs while a key is held', '... ja keera nuppe, kui klahv on all')
    x, y = s.at('cutoff')
    s.ctl.key(KEY['z'], True)
    s.move(x - 60, y, 0.6); s.ctl.button(272, True); s.move(x + 60, y, 1.5); s.move(x - 50, y, 1.5); s.move(x + 40, y, 1.0); s.ctl.button(272, False)
    s.ctl.key(KEY['z'], False); time.sleep(0.3)
    s.chord('zbq', 1.5)
    x, y = s.at('close'); s.click(x, y, 0.5); time.sleep(0.5)


def sc_learn(s):
    s.record()
    s.say('Learn a song: pick one from the list', 'Õpi laulu: vali see loendist')
    s.button(B['SONG'], 0.6); time.sleep(0.6)
    s.button(B['ROW'], 0.6); time.sleep(0.6)
    s.say('LISTEN: the program plays and the notes fall onto the keys', 'LISTEN: programm mängib ja noodid langevad klahvidele')
    s.button(B['LISTEN'], 0.5); s.go(); time.sleep(8)
    s.say('WAIT: the song waits until you press the right keys', 'WAIT: laul ootab, kuni vajutad õiged klahvid')
    s.button(B['RESTART'], 0.4); s.button(B['WAIT'], 0.5); s.go()
    t0 = time.time()
    while time.time() - t0 < 20:
        due = [int(v) for v in s.d().get('due', [''])[0].split()]
        for n in due:
            p = s.keypos(n)
            if p:
                s.move(p[0], p[1], 0.35); s.ctl.button(272, True); time.sleep(0.12); s.ctl.button(272, False)
        time.sleep(0.1)
    s.say('The staff shows the notes, the lyrics follow', 'Noodijoonestik näitab noodid')
    s.button(B['STAFF'], 0.6); time.sleep(5)
    s.say('Practise one hand, slow down, loop a hard bar', 'Harjuta ühte kätt, aeglusta, kordus raskele kohale')
    s.button(B['HANDS'], 0.6); time.sleep(1.0); s.button(B['HANDS'], 0.6); time.sleep(1.0)
    s.button(B['TEMPO'], 0.6); s.button(B['PREV'], 0.4); s.button(B['PREV'], 0.4); s.button(B['PREV'], 0.4)
    s.button(B['CLICK'], 0.5); time.sleep(3)
    s.button(B['LOOP'], 0.5); time.sleep(3); s.button(B['LOOP'], 0.5)
    s.say('PLAY: the keys count when they are on time; the score is kept', 'PLAY: klahv loeb, kui see on õigel ajal; tulemus jäetakse meelde')
    s.button(B['CLICK'], 0.4); s.button(B['PLAY'], 0.5); s.button(B['RESTART'], 0.4); s.go()
    t0 = time.time()
    while time.time() - t0 < 14:
        due = [int(v) for v in s.d().get('due', [''])[0].split()]
        for n in due:
            p = s.keypos(n)
            if p:
                s.move(p[0], p[1], 0.2); s.ctl.button(272, True); time.sleep(0.1); s.ctl.button(272, False)
        time.sleep(0.05)
    print('   lesson:', s.d().get('lesson'), file=sys.stderr)
    s.say('Help is always one press away', 'Abi on alati ühe vajutuse kaugusel')
    s.button(B['HELP'], 0.6); time.sleep(4); s.nav('esc'); time.sleep(0.5)


def sc_write(s):
    s.record()
    s.say('Write your own music', 'Kirjuta oma muusikat')
    s.open_writer()
    s.ctrl('wlen4'); s.ctrl('wkeysharp')
    s.say('Press keys: the notes appear on the staff (here in G major)', 'Vajuta klahve: noodid ilmuvad noodijoonestikule (siin G-duur)')
    s.keys('tyui', 0.45); s.ctrl('wp'); s.keys('rirt', 0.45)
    s.pic('-a')
    s.say('Lengths, dots, triplets, staccato, dynamics', 'Pikkused, punktid, triolid, staccato, dünaamika')
    s.ctrl('wlen8'); s.ctrl('wf'); s.ctrl('wstacc'); s.keys('tyturtyu', 0.3); s.ctrl('wstacc')
    s.ctrl('wtrip'); s.keys('qwe', 0.3); s.ctrl('wtrip'); s.ctrl('wlen4'); s.keys('rtw', 0.35)
    s.pic('-b')
    s.say('Signs: fermata, trill, mordent, grace note', 'Märgid: fermaat, trill, mordent, ilunoot')
    s.ctrl('wfermata'); s.keys('t', 0.4); s.ctrl('wfermata')
    s.ctrl('wtrill'); s.keys('i', 0.4); s.ctrl('wtrill')
    s.ctrl('wmordent'); s.keys('y', 0.4); s.ctrl('wmordent')
    s.ctrl('wgrace'); s.keys('u', 0.3); s.ctrl('wgrace'); s.keys('i', 0.4)
    s.pic('-c')
    s.say('Repeat signs, meter and tempo changes, D.C. and Fine', 'Kordusmärgid, taktimõõdu ja tempo muutused, D.C. ja Fine')
    s.nav('home'); s.ctrl('wrepstart'); s.nav('end'); s.nav('left'); s.ctrl('wrepend'); s.nav('end')
    s.ctrl('wmeter'); s.ctrl('wfaster'); s.ctrl('wfaster'); s.ctrl('wfaster'); s.keys('tyu', 0.35)
    s.nav('left'); s.ctrl('wfine'); s.nav('end'); s.ctrl('writ'); s.keys('ytr', 0.4); s.nav('left'); s.ctrl('wdc'); s.nav('end')
    s.pic('-d')
    s.say('Slurs, hairpins and transposing the whole piece', 'Kaared, hairpin-id ja kogu pala transponeerimine')
    s.nav('home'); s.nav('right', 4, shift=True); s.ctrl('wslur'); s.nav('esc')
    s.ctrl('wall'); s.ctrl('wcresc'); s.nav('esc')
    s.ctrl('wtrup'); s.ctrl('wtrdown')
    s.pic('-e')
    s.say('Up to four voices in a hand', 'Kuni neli häält ühes käes')
    s.nav('home'); s.ctrl('wvoice'); s.ctrl('wlen2'); s.keys('qwqwqw', 0.45)
    s.pic('-f')
    for _ in range(3): s.ctrl('wvoice')
    s.say('Parts with sounds of their own, a left hand, a drum kit', 'Partiid oma heliga, vasak käsi, trummid')
    s.ctrl('wpart')
    s.ctrl('wsound', 0.8); s.ctrl('wpk3', 0.8); s.ctrl('wpk0', 0.8)           # the sound chooser: Guitar, Nylon
    s.nav('home'); s.ctrl('whand'); s.ctrl('whand'); s.keys('zbzbzbzb', 0.45)
    s.pic('-g')
    s.ctrl('wpart'); s.ctrl('wsoundprev'); s.ctrl('whand'); s.ctrl('whand'); s.nav('home'); s.ctrl('wlen8'); s.keys('zgxgzgxgzgxgzgxg', 0.2)
    s.pic('-h')
    s.say('Mix: volume, pan, a change of sound in the middle', 'Miks: helitugevus, panoraam, heli vahetus keset pala')
    s.ctrl('wpart'); s.ctrl('wvolm'); s.ctrl('wvolm'); s.ctrl('wpanl'); s.ctrl('wpanl')
    s.nav('home'); s.nav('right', 8); s.ctrl('wpch')
    s.ctrl('wsound', 0.8); s.ctrl('wpk5', 0.8); s.ctrl('wpk0', 0.8)           # a new sound from here: Strings, Violin
    s.pic('-i')
    s.say('A third staff for the pedal', 'Kolmas noodirida pedaalile')
    s.ctrl('whand'); s.ctrl('whand'); s.ctrl('whand'); s.nav('home'); s.ctrl('wlen1'); s.keys('zx', 0.6)
    s.pic('-j')
    s.say('Words and chords go under the notes', 'Sõnad ja akordid lähevad nootide alla')
    s.ctrl('wtext'); s.type('la la la la la', 0.12); s.ctrl('wlyrics')
    s.pic('-k')
    s.say('Play it back with all its sounds: repeats, jumps and tempo included', 'Mängi see tagasi kõigi helidega: kordused, hüpped ja tempo kaasa arvatud')
    s.ctrl('wzoomout'); s.ctrl('wzoomout')
    s.button(B['BAND'], 0.5)
    s.nav('home'); s.ctrl('wplay', 0.5); time.sleep(26); s.pic('-l'); s.ctrl('wplay', 0.3)
    s.say('Save it as a MIDI file or MusicXML', 'Salvesta MIDI-failina või MusicXML-ina')
    s.ctrl('wname'); s.type('demo tune', 0.1); s.ctrl('wsave'); time.sleep(1.5); s.ctrl('wxml'); time.sleep(2.0)
    s.pic('-m')


def sc_record(s):
    s.record()
    s.say('Or play it in: the program counts one bar and writes what you play', 'Või mängi sisse: programm loeb ühe takti ette ja kirjutab, mida mängid')
    s.open_writer()
    s.ctrl('wsnap'); time.sleep(0.4)
    s.ctrl('wrec', 0.6); time.sleep(2.5)
    s.keys('tyui', 0.6); s.keys('uyrt', 0.6)
    s.ctrl('wrec', 0.4); time.sleep(0.8)
    s.say('The notes are rounded to the grid and are on the staff', 'Noodid ümardatakse ruudustikule ja on noodijoonestikul')
    s.nav('home'); s.ctrl('wplay', 0.5); time.sleep(6); s.ctrl('wplay', 0.3)
    s.pic('-a')


SCENES = [('play', sc_play), ('lab', sc_lab), ('learn', sc_learn), ('write', sc_write), ('record', sc_record)]


def run(names):
    have = subprocess.run(['pactl', 'list', 'short', 'sinks'], capture_output=True, text=True).stdout
    if '\t%s\t' % SINK in have: sys.exit('a sink %s is already there' % SINK)
    mod = subprocess.run(['pactl', 'load-module', 'module-null-sink', 'sink_name=' + SINK, 'sink_properties=device.description=' + SINK],
                         capture_output=True, text=True, check=True).stdout.strip()
    try:
        time.sleep(0.5)
        for name, f in SCENES:
            if name not in names: continue
            s = None
            try:
                s = Scene(name); time.sleep(0.5); f(s); s.finish()
            except Exception as e:
                import traceback; traceback.print_exc()
                print('!! scene %s failed: %r' % (name, e), file=sys.stderr)
            finally:
                if s: s.close()
    finally:
        subprocess.run(['pactl', 'unload-module', mod])


def esc(t): return t.replace('\\', '\\\\').replace(':', '\\:').replace("'", '’').replace(',', '\\,').replace('%', '\\%')


def draw(text, size, y, bold=True, colour='white', extra=''):
    return "drawtext=fontfile=%s:text='%s':fontsize=%d:fontcolor=%s:x=(w-text_w)/2:y=%d%s" % (FONT if bold else FONT2, esc(text), size, colour, y, extra)


def encode(*a):
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', *a], check=True, timeout=900)


def card(out, seconds, lines):
    vf = ['format=yuv420p']
    for i, (text, size, y, colour) in enumerate(lines):
        vf.append(draw(text, size, y, i == 0, colour, ":alpha='min(1\\,max(0\\,(t-%.2f)/0.7))'" % (0.3 + i * 0.8)))
    vf.append('fade=t=in:st=0:d=0.5,fade=t=out:st=%.2f:d=0.6' % (seconds - 0.6))
    encode('-f', 'lavfi', '-i', 'color=c=0x16223a:s=1280x720:r=30:d=%.1f' % seconds, '-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=stereo', '-vf', ','.join(vf),
           '-t', str(seconds), '-c:v', 'libx264', '-crf', '18', '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-ar', '48000', '-ac', '2', out)


def dur(f): return float(subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=duration', '-of', 'csv=p=0', f], capture_output=True, text=True).stdout)


def join(langs=('en', 'et')):
    for li, lang in ((('en', 'et').index(l), l) for l in langs):
        card(W('synth-title-card-%s.mp4' % lang), 6.0, [('MellaGUI Synth', 90, 230, '0xffd166'),
                                       (('A keyboard instrument that plays, teaches and writes music', 'Klaviatuurpill, mis mängib, õpetab ja kirjutab muusikat')[li], 32, 380, 'white'),
                                       (('The sound is the program\'s own, recorded from it', 'Heli on programmi enda ja salvestatud selle seest')[li], 24, 450, '0xaab6cc')])
        card(W('synth-end-card-%s.mp4' % lang), 5.0, [(('Play, learn, write', 'Mängi, õpi, kirjuta')[li], 72, 260, '0xffd166'),
                                     ('MellaGUI', 36, 390, 'white')])
        parts, jobs = [], []
        for name, _ in SCENES:
            src, marks = W('synth-%s.mp4' % name), W('synth-%s.marks' % name)
            if not os.path.exists(src): print('missing scene', name, file=sys.stderr); continue
            d = dur(src); m = [l.split('\t') for l in open(marks).read().splitlines() if l]
            vf = ['fps=30,scale=1280:720,setsar=1,format=yuv420p']
            for i, (t, *texts) in enumerate(m):
                a = float(t) + 0.2
                b = min(a + 8.0, float(m[i + 1][0]) if i + 1 < len(m) else d)
                vf.append(draw(texts[li], 30, 14, extra=":box=1:boxcolor=black@0.65:boxborderw=12:enable='between(t,%.2f,%.2f)'" % (a, b)))
            vf.append('fade=t=in:st=0:d=0.35,fade=t=out:st=%.2f:d=0.35' % max(0, d - 0.35))
            out = W('synth-%s-%s.mp4' % (name, lang))
            jobs.append(('-i', src, '-filter_complex', '[0:v]%s[v];[0:a]aresample=48000,aformat=channel_layouts=stereo,apad[a]' % ','.join(vf),
                         '-map', '[v]', '-map', '[a]', '-t', '%.3f' % d, '-c:v', 'libx264', '-crf', '20', '-preset', 'fast', '-c:a', 'aac', '-b:a', '160k', out))
            parts.append(out)
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(lambda a: encode(*a), jobs))
        lst = W('synth-list-%s.txt' % lang)
        open(lst, 'w').write(''.join("file '%s'\n" % p for p in [W('synth-title-card-%s.mp4' % lang), *parts, W('synth-end-card-%s.mp4' % lang)]))
        out = W('mellagui-synth-demo-%s.mp4' % lang)
        encode('-f', 'concat', '-safe', '0', '-i', lst, '-c', 'copy', '-movflags', '+faststart', out)
        print('saved', out, '%.0f s' % dur(out))


if __name__ == '__main__':
    args = sys.argv[1:]
    if args[:1] == ['join']:
        join(args[1:] or ('en', 'et'))
        sys.exit()
    if '--shots' in args:
        SHOTS = True; args.remove('--shots')
    no_join = '--no-join' in args
    args = [a for a in args if a != '--no-join']
    run(args or [n for n, _ in SCENES])
    if not SHOTS and not no_join:
        join()
