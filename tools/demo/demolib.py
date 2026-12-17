"""tools/demo (README.md there). Helpers: an isolated headless MellaGUI session with fake cameras and a fake smart-home cloud, driven through the control socket."""
import os, sys, time, subprocess, tempfile, shutil, json, re
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WORK = os.environ.get('MELLAGUI_DEMO_DIR') or os.path.join(ROOT, 'build', 'demo')      # where the clips go
os.makedirs(WORK, exist_ok=True)
def W(name): return name if os.path.isabs(name) else os.path.join(WORK, name)
RUNTIME = os.environ.get('XDG_RUNTIME_DIR') or '/run/user/%d' % os.getuid()             # the real one, for the sound server
sys.path.insert(0, ROOT + '/tests')
from wlclient import Ctl

KEY = {c: k for k, c in enumerate('qwertyuiop', 16)}
KEY.update({c: k for k, c in enumerate('asdfghjkl', 30)}); KEY.update({c: k for k, c in enumerate('zxcvbnm', 44)})
KEY.update({c: k for k, c in enumerate('1234567890', 2)})
KEY.update({' ': 57, '\n': 28, 'esc': 1, 'up': 103, 'down': 108, 'left': 105, 'right': 106, 'tab': 15, 'bksp': 14, '/': 53, '.': 52})
KEY['=']=13
SHIFTED = {'*': '8', '+': '=', '(': '9', ')': '0', '^': '6'}
KEY_LSHIFT, KEY_LCTRL, KEY_LALT, KEY_LMETA = 42, 29, 56, 125

class Session:
    def __init__(self, w=1280, h=720, name='dm0', extra=(), sound=False, sink='mgdemo'):
        self.w, self.h = w, h
        self.tmp = tempfile.mkdtemp(prefix='mgdemo')
        t = self.tmp
        self.home = t + '/home'
        for d in ('Documents', 'Pictures', 'Videos', 'Projects/mellagui', 'Music', 'Downloads', 'config', 'data', 'cache', 'rec'):
            os.makedirs(os.path.join(self.home if d[0].isupper() else t, d), exist_ok=True)
        self.env = dict(os.environ, HOME=self.home, XDG_RUNTIME_DIR=t, WAYLAND_DISPLAY=name, XDG_CACHE_HOME=t + '/cache',
                        XDG_CONFIG_HOME=t + '/config', XDG_DATA_HOME=t + '/data', MELLAGUI_MEOW_PLAYER='none',
                        MELLAGUI_RECORD_SYSTEM_SRC='none', MELLAGUI_RECORD_MIC_SRC='none', MELLAGUI_RECORD_VIEWER='none',
                        MELLAGUI_RECORD_FILES='none', MELLAGUI_RECORD_DIR=t + '/rec', MELLAGUI_CCTV_NO_WATCH='1',
                        MELLAGUI_CCTV_PLAYER='none', MELLAGUI_CCTV_FILES='none', MELLAGUI_SMART_NO_BACKGROUND='1',
                        MELLAGUI_TUYA_LAN_FAKE='', MELLAGUI_CCTV_DIR=t + '/cctv-out')
        for k in ('MELLAGUI_FONT_UI', 'MELLAGUI_CONFIG', 'MELLAGUI_FONT'): self.env.pop(k, None)
        if sound:
            self.env.update(PULSE_SINK=sink, MELLAGUI_SOUND_FORCE='1', PULSE_SERVER='unix:' + RUNTIME + '/pulse/native', MELLAGUI_RECORD_SYSTEM_SRC='pulse:%s.monitor' % sink)
            self.env.pop('MELLAGUI_MEOW_PLAYER', None)
        self.procs = []
        self.sock = t + '/ctl'
        self.comp = subprocess.Popen([ROOT + '/build/mellagui', '--backend', 'headless', '--size', f'{w}x{h}', '--socket', name, '--control', self.sock, *extra],
                                     env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            if os.path.exists(self.sock): break
            time.sleep(0.05)
        self.ctl = Ctl(self.sock)
        self.t0 = None; self.marks = []

    # ---- programs
    def start(self, prog, *args, **env):
        p = subprocess.Popen([ROOT + '/build/' + prog, *args], env=dict(self.env, **env), cwd=self.home, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.procs.append(p); return p
    def spawn(self, cmd, **kw):
        p = subprocess.Popen(cmd, env=self.env, **kw); self.procs.append(p); return p

    # ---- windows
    def wins(self): return self.ctl.windows()['windows']
    def win(self, app, timeout=8.0):
        end = time.time() + timeout
        while time.time() < end:
            for w in self.wins():
                if w['app_id'] == app: return w
            time.sleep(0.1)
        raise RuntimeError('no window ' + app)
    # ---- pointer
    pos = (640, 360)
    def move(self, x, y, sec=0.6):
        x0, y0 = self.pos; n = max(2, int(sec * 40))
        for i in range(1, n + 1):
            k = i / n; k = k * k * (3 - 2 * k)
            self.ctl.abs(x0 + (x - x0) * k, y0 + (y - y0) * k); time.sleep(sec / n)
        self.pos = (x, y)
    def click(self, x, y, sec=0.5, code=272):
        self.move(x, y, sec); time.sleep(0.08); self.ctl.button(code, True); time.sleep(0.06); self.ctl.button(code, False); time.sleep(0.15)
    def dbl(self, x, y, sec=0.5):
        self.move(x, y, sec); time.sleep(0.08)
        for _ in range(2): self.ctl.button(272, True); time.sleep(0.04); self.ctl.button(272, False); time.sleep(0.06)
        time.sleep(0.15)
    def drag(self, x0, y0, x1, y1, sec=0.8):
        self.move(x0, y0, 0.4); self.ctl.button(272, True); time.sleep(0.1); self.move(x1, y1, sec); self.ctl.button(272, False); time.sleep(0.2)
    def type(self, text, delay=0.07):
        for ch in text:
            if ch in SHIFTED:
                self.ctl.key(KEY_LSHIFT, True); self.ctl.tap(KEY[SHIFTED[ch]]); self.ctl.key(KEY_LSHIFT, False)
            elif ch.isupper():
                self.ctl.key(KEY_LSHIFT, True); self.ctl.tap(KEY[ch.lower()]); self.ctl.key(KEY_LSHIFT, False)
            else: self.ctl.tap(KEY[ch])
            time.sleep(delay)
    def tap(self, k, n=1, delay=0.1):
        for _ in range(n): self.ctl.tap(KEY[k] if isinstance(k, str) else k); time.sleep(delay)
    def combo(self, mods, k):
        for m in mods: self.ctl.key(m, True)
        self.ctl.tap(KEY[k] if isinstance(k, str) else k)
        for m in reversed(mods): self.ctl.key(m, False)
    def shot(self, name):
        p = self.tmp + '/s.ppm'; self.ctl.dump(p)
        subprocess.run(['python3', ROOT + '/tools/ppm2png.py', p, name], check=True)
    def mark(self, label):
        self.marks.append((time.time() - self.t0 if self.t0 else 0.0, label))

    def close(self):
        for p in self.procs:
            if p.poll() is None: p.terminate()
        for p in self.procs:
            try: p.wait(3)
            except Exception: p.kill()
        self.comp.terminate(); self.comp.wait()
        shutil.rmtree(self.tmp, ignore_errors=True)

# ---------------- content
def ff(*a):
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', *a], check=True, timeout=60)

def make_files(s):
    P, D, V = s.home + '/Pictures', s.home + '/Documents', s.home + '/Videos'
    srcs = [('sunrise', 'gradients=s=1600x1000:c0=0xff7e5f:c1=0x2b5876:c2=0xfeb47b:nb_colors=3:speed=0.02:d=1'),
            ('mandelbrot', 'mandelbrot=s=1600x1000:start_scale=0.5:end_scale=0.01:end_pts=40'),
            ('colour test', 'testsrc2=s=1600x1000:d=1'),
            ('cells', 'cellauto=s=1600x1000:rule=110:full=1:scroll=0'),
            ('plasma', 'life=s=800x500:mold=10:r=10:ratio=0.2:death_color=#006080:life_color=#ffd060,scale=1600:1000:flags=neighbor')]
    for i, (name, src) in enumerate(srcs):
        extra = ['-ss', '3'] if name == 'mandelbrot' else []
        ff('-f', 'lavfi', '-i', src, *extra, '-frames:v', '1', f'{P}/{name}.jpg', '-q:v', '3')
    ff('-f', 'lavfi', '-i', 'testsrc2=s=640x360:r=25', '-t', '6', '-c:v', 'libx264', '-pix_fmt', 'yuv420p', V + '/zoom.mp4')
    open(D + '/README.md', 'w').write('# MellaGUI\n\nA desktop written from scratch:\n\n* its own **Wayland** server, no libwayland\n* a window manager with tiling, overview and workspaces\n* a file manager, a terminal, an editor, a picture editor\n* cameras, a smart home, games and a cat named *Tom*\n\n```c\nint main(void) { return lm_loop_run(); }\n```\n')
    open(D + '/notes.txt', 'w').write('Shopping list\n- milk\n- bread\n- cat food\n\nCall Mari on Friday.\n')
    open(D + '/budget.csv', 'w').write('month,income,spent\nJan,2100,1650\nFeb,2100,1720\nMar,2150,1580\nApr,2150,1940\n')
    open(s.home + '/Projects/mellagui/main.c', 'w').write('#include <stdio.h>\n\nint main(void)\n{\n\tputs("hello from MellaGUI");\n\treturn 0;\n}\n')

def make_cameras(s):
    """Two fake XiongMai cameras (tests/fake_dvrip.py); returns the cctv.conf path."""
    conf = s.tmp + '/cctv.conf'; lines = []
    for name, src in (('Garden', 'life=s={}:mold=15:r=10:ratio=0.15:death_color=#103020:life_color=#80ff80'),
                      ('Terrace', 'testsrc2=s={}:r=10')):
        d = s.tmp + '/cam-' + name; os.makedirs(d)
        for st, size in (('sub', '352x264'), ('main', '640x480')):
            vf = ',scale=%s:flags=neighbor' % size.replace('x', ':') if name == 'Garden' else ''
            gen = src.format('160x120' if name == 'Garden' else size) + ('' if name == 'Terrace' else vf)
            ff('-f', 'lavfi', '-i', gen, '-t', '12', '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-g', '10', '-bf', '0',
               '-x264-params', 'aud=1:repeat-headers=1', '-f', 'h264', f'{d}/{st}.h264')
            open(f'{d}/{st}.size', 'w').write(size.replace('x', ' '))
        log = open(d + '/log', 'w')
        p = subprocess.Popen([sys.executable, ROOT + '/tests/fake_dvrip.py', d, '--password', 'demo'], stdout=log, stderr=subprocess.STDOUT)
        s.procs.append(p)
        for _ in range(200):
            m = re.search(r'port (\d+)', open(d + '/log').read())
            if m: break
            time.sleep(0.05)
        lines.append('%s 127.0.0.1:%s admin demo' % (name, m[1]))
    open(conf, 'w').write('\n'.join(lines) + '\n'); os.chmod(conf, 0o600)
    s.env['MELLAGUI_CCTV_CONF'] = conf
    return conf

def make_cloud(s):
    """A fake Smart Life cloud (tests/fake_tuya.py) with four made-up devices."""
    def fn(code, typ, values='{}'): return {'code': code, 'type': typ, 'values': values}
    pct = '{"unit":"%","min":0,"max":100,"scale":0,"step":1}'
    devs = [
      {'id': 'lamp', 'home': 7, 'name': 'Living room lamp', 'category': 'cz', 'online': True, 'status': {'switch_1': True, 'cur_power': 85},
       'functions': [fn('switch_1', 'Boolean')], 'status_spec': [fn('cur_power', 'Integer', '{"unit":"W","min":0,"max":50000,"scale":1,"step":1}')]},
      {'id': 'blind', 'home': 7, 'name': 'Bedroom blind', 'category': 'cl', 'online': True, 'status': {'control': 'stop', 'percent_control': 40},
       'functions': [fn('control', 'Enum', '{"range":["open","stop","close"]}'), fn('percent_control', 'Integer', pct)], 'status_spec': []},
      {'id': 'robot', 'home': 7, 'name': 'Robot vacuum', 'category': 'sd', 'online': True, 'status': {'power_go': False, 'mode': 'standby', 'electricity_left': 87},
       'functions': [fn('power_go', 'Boolean'), fn('mode', 'Enum', '{"range":["standby","smart","spiral"]}')], 'status_spec': [fn('electricity_left', 'Integer', pct)]},
      {'id': 'desk', 'home': 7, 'name': 'Desk power strip', 'category': 'pc', 'online': True, 'status': {'switch_1': True, 'switch_2': False},
       'functions': [fn('switch_1', 'Boolean'), fn('switch_2', 'Boolean')], 'status_spec': []},
    ]
    st = s.tmp + '/cloud.json'
    json.dump({'user_code': 'abc123', 'scan_after': 2, 'homes': [{'ownerId': 7, 'name': 'Home'}], 'devices': devs}, open(st, 'w'))
    p = subprocess.Popen([sys.executable, ROOT + '/tests/fake_tuya.py', st, s.tmp + '/cloud.log'], stdout=subprocess.PIPE)
    s.procs.append(p)
    s.env['MELLAGUI_TUYA_ENDPOINT'] = 'http://127.0.0.1:' + p.stdout.readline().decode().split()[1]

def make_server(s):
    """Env for mellagui-server with the tests' stand-ins for systemctl, sudo and the machine's files (nothing real is read or changed)."""
    import types, importlib
    tm = importlib.import_module('test_mellagui')
    d = s.tmp + '/server'; os.makedirs(d)
    root = tm.TestServer.tree(types.SimpleNamespace(), d)
    bin = d + '/bin'; os.makedirs(bin)
    src = open(ROOT + '/tests/test_mellagui.py').read()
    names = re.search(r"for name in \(('systemctl'.*?)\):\n\s+os\.symlink", src, re.S)[1]
    for n in re.findall(r"'([^']+)'", names):
        os.symlink(ROOT + '/tests/fake_server_prog.py', f'{bin}/{n}')
    T = ROOT + '/tests/'
    return dict(MELLAGUI_SUDO=T + 'fake_sudo.py', MELLAGUI_SERVER_HELPER=ROOT + '/build/mellagui-server-helper', MELLAGUI_HELPER_ROOT=root,
                MELLAGUI_HELPER_BIN=bin, FAKE_HELPER_LOG=d + '/helper.log', FAKE_SUDO_LOG=d + '/sudo.log', MELLAGUI_SERVER_OPENED=d + '/opened',
                MELLAGUI_LSBLK=T + 'fake_lsblk.py', MELLAGUI_SYSTEMCTL=T + 'fake_systemctl.py', MELLAGUI_JOURNALCTL=T + 'fake_journalctl.py',
                FAKE_SYSTEMCTL_LOG=d + '/systemctl.log', FAKE_SYSTEMCTL_SERVER='1', MELLAGUI_SYS_ROOT=root, MELLAGUI_SERVER_DUMP=d + '/dump',
                HOME=d, MELLAGUI_APT=bin + '/apt-get')
