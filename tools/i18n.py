#!/usr/bin/env python3
"""Every on-screen text of the translated sources goes through tr() / trc() / trn() / N_() (src/lang.h), and data/lang/<code>/*.lang holds it.

    tools/i18n.py               check (exit status 1: something is missing)
    tools/i18n.py --candidates  the literals that look like text and are neither marked nor listed in tools/i18n-notext.txt
    tools/i18n.py --keys        the texts that are marked, with their file
    tools/i18n.py --new CODE [NAME]
                                data/lang/CODE/ with every text and an empty translation to fill in (NAME: the language's own, "Suomi");
                                an empty one stays English on the screen, and the check counts it as missing

A literal "looks like text" when it has two words or starts like one, or is passed to a function that draws. One that is not for the
screen (a command, a name in a file or on the wire) and yet looks so is listed in tools/i18n-notext.txt as `file<TAB>"literal"`.
Log messages, the headless control socket's replies and protocol errors are left out by the names of their functions: they stay English.
"""
import glob
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
# The sources that are translated. A program is added here when its texts have been marked.
SCOPE = ['src/*.c', 'client/mellagui-calc.c', 'client/convert.c', 'client/wlwin.c', 'client/wltext.c', 'client/wlclip.c'] + ['client/mellagui-settings.c', 'client/settingshelp.c', 'client/aiconf.c', 'client/printers.c', 'client/mellagui-quick.c', 'client/eq.c', 'client/eqspec.c', 'client/mellagui-calendar.c', 'client/events.c', 'client/mellagui-notify.c', 'client/mellagui-notes.c', 'client/mellagui-status.c', 'client/drives.c', 'client/btctl.c', 'client/mellagui-run.c', 'client/mellagui-desktop.c', 'client/ficons.c', 'client/fthumbs.c', 'client/mellagui-gadget.c', 'client/deskcard.c', 'client/weather.c', 'client/spotprice.c', 'client/stocks.c', 'client/mellagui-gadgets.c', 'client/mellagui-keys.c', 'client/mellagui-timer.c', 'client/mellagui-shot.c', 'client/wlarea.h', 'client/wlcard.h', 'client/wlclip.h', 'client/wlconvert.h', 'client/wlhelp.h', 'client/wlpicker.h', 'client/wlpop.h', 'client/wlrail.h', 'client/wlsbar.h', 'client/wltabs.h', 'client/wltext.h', 'client/wltrash.h', 'client/wlwatch.h', 'client/wlwin.h'] + ['client/mellagui-files.c', 'client/mellagui-edit.c', 'client/mellagui-view.c', 'client/mellagui-archive.c', 'client/mellagui-du.c', 'client/mellagui-term.c', 'client/termpanel.c', 'client/arcio.c', 'client/archread.c', 'client/fplaces.c', 'client/sftp.c', 'client/smb.c', 'client/smbfs.c'] + ['client/mellagui-solitaire.c', 'client/mellagui-mahjong.c', 'client/mellagui-sokoban.c', 'client/mellagui-reversi.c', 'client/mellagui-tetris.c', 'client/mellagui-hop.c', 'client/mellagui-rooftop.c', 'client/mellagui-chess.c', 'client/mellagui-draughts.c', 'client/mellagui-gomoku.c', 'client/chess.c', 'client/chessai.c', 'client/chessbook.c', 'client/chessclaude.c', 'client/draughts.c', 'client/draughtsai.c', 'client/reversi.c', 'client/gomoku.c', 'client/hop.c', 'client/hopedit.c', 'client/hopsound.c', 'client/rooftop.c', 'client/roofedit.c', 'client/rooflist.c', 'client/rooflevels.h', 'client/chessart.h', 'client/score.c'] + ['client/mellagui-pdf.c', 'client/mellagui-scan.c', 'client/mellagui-record.c', 'client/mellagui-cam.c', 'client/mellagui-bluetooth.c', 'client/mellagui-monitor.c', 'client/mellagui-top.c', 'client/mellagui-greeter.c', 'client/mellagui-greetd.c', 'client/mellagui-face.c', 'client/mellagui-mouse.c', 'client/mellagui-tom.c', 'client/mellagui-matrix.c', 'client/mellagui-disco.c', 'client/mellagui-newyear.c', 'client/mellagui-equalizer.c', 'client/mellagui-weather.c', 'client/mellagui-stocks.c', 'client/mellagui-music.c', 'client/mellagui-photos.c', 'client/pdfread.c', 'client/camfx.c', 'client/musictags.c', 'client/scandoc.c', 'client/askclaude.c', 'client/faceid.c', 'client/camsound.c', 'client/photofaces.c', 'client/photothumb.c'] + ['client/mellagui-tv.c', 'client/tvlist.c', 'client/tvremind.c', 'client/tvplay.c', 'client/tvcast.c', 'client/feeds.c', 'client/mellagui-smart.c', 'client/tuya.c', 'client/tuyalan.c', 'client/smartsched.c', 'client/smartscene.c', 'client/smartfav.c'] + ['client/mellagui-cctv.c', 'client/cctvhelp.h', 'client/cctvform.c', 'client/cctvalarm.c', 'client/cctvctl.c', 'client/dvrip.c', 'client/cctvperson.c', 'client/cctvpeople.c', 'client/cctvconf.c', 'client/cctvcast.c', 'client/cctvrec.c', 'client/cctvarch.c', 'client/cctvtalk.c', 'client/cctvsounds.c', 'client/cctvlamp.c', 'client/cctvlapse.c', 'client/cctvfind.c', 'client/cctvwho.c', 'client/cctvpath.c'] + ['client/mellagui-mail.c', 'client/mailmsg.c', 'client/imap.c', 'client/smtp.c', 'client/mailedit.c', 'client/mailoauth.c', 'client/mailnet.c', 'client/mailauto.c', 'client/mailbook.c', 'client/mailwatch.c', 'client/mailhtml.c', 'client/mailthread.c', 'client/mailcache.c', 'client/htmlview.c'] + ['client/mellagui-paint.c', 'client/mellagui-draw.c', 'client/writer.c', 'client/vecdoc.c', 'client/gifframes.c'] + ['client/mellagui-server.c', 'client/mellagui-server-helper.c', 'client/srvai.c', 'client/srvapt.c', 'client/srvbackup.c', 'client/srvcont.c', 'client/srvcron.c', 'client/srvdisk.c', 'client/srvedit.c', 'client/srvform.c', 'client/srvfstab.c', 'client/srvmail.c', 'client/srvnet.c', 'client/srvnfs.c', 'client/srvsess.c', 'client/srvsmb.c', 'client/srvtimer.c', 'client/srvufw.c', 'client/srvrules.h', 'client/srvbackup.h', 'client/srvnet.h', 'client/srvnfs.h', 'client/srvai.h'] + ['client/mellagui-synth.c', 'client/synth.c', 'client/sf2.c', 'client/midi.c', 'client/song.c', 'client/lesson.c', 'client/staffview.c', 'client/soundlab.c', 'client/accomp.c', 'client/gmnames.h', 'client/song.h', 'client/song_data.h'] + ['client/mellagui-blocks.c', 'client/blocks.c', 'client/blocksbuild.c', 'client/blockshero.c', 'client/blocksmobs.c', 'client/blockspath.c', 'client/blockspets.c', 'client/blocksview.c'] + ['client/cellar.c', 'client/cellarart.c', 'client/cellaredit.c', 'client/cellaredit_ui.c', 'client/cellarkeys.c', 'client/cellarview.c', 'client/mellagui-cellar.c'] + ['client/cellaredithelp.h'] + ['client/vecbool.c', 'client/gazering.c', 'client/tomtree.c', 'client/tombowl.c', 'client/tomsnow.c', 'client/netstream.c', 'client/ffaudio.c', 'client/ffdec.c', 'client/ffpipe.c', 'client/audiocap.c', 'client/certread.c', 'client/dataread.c', 'client/decomp.c', 'client/elfread.c', 'client/fontread.c', 'client/parquet.c', 'client/xlsxread.c']
# Whole files with nothing for the screen: protocol tables, readers of file formats, the headless test backend.
NOT_GUI = {'src/protocol.c', 'src/backend_headless.c', 'src/font.c', 'src/gl.c', 'src/logind.c', 'src/dmabuf.c', 'src/edid.c', 'src/wlc.c',
           'src/jpeg.c', 'src/ttf.c', 'src/mp4.c', 'src/mp4read.c', 'src/h264dec.c', 'src/h264enc.c'}
NOTEXT = os.path.join(ROOT, 'tools', 'i18n-notext.txt')

MARK = {'tr': (0,), 'N_': (0,), 'trc': (1,), 'trn': (0, 1)}
QUIET = re.compile(r'^(lm_info|lm_warn|lm_error|lm_debug|lm_trace|LM_LOG|getenv|setenv|unsetenv|strcmp|strncmp|strcasecmp|strncasecmp|strstr|'
                   r'strcasestr|memcmp|sscanf|fopen|assert|_Static_assert|ctl_reply|lm_resource_post_error|lm_client_post_error|fail|FAIL|'
                   r'BAD|CHECK|werr|bus_call|meminfo_value|proc_value|after_prefix|after|lm_conf_parse)$')
DRAWS = re.compile(r'(draw_text|draw_string|wlwin_text|text_centered|add_line|menu_fill|lm_wm_notify|_text$|_text_bold$|_text_c$|label)')
TOKEN = re.compile(r'(?P<c>//[^\n]*|/\*.*?\*/)|(?P<pp>^[ \t]*#[ \t]*include[^\n]*)|(?P<s>"(?:\\.|[^"\\\n])*")|'
                   r"(?P<ch>'(?:\\.|[^'\\\n])*')|(?P<id>[A-Za-z_]\w*)|(?P<nl>\n)|(?P<p>\S)", re.S | re.M)


def literals(path):
    """(line, text as written without the quotes, the calls around it, the argument's number in the innermost one)"""
    with open(path, encoding='utf-8') as f:
        src = f.read()
    out, stack, ident, line, joined = [], [], None, 1, False
    for m in TOKEN.finditer(src):
        kind, t = m.lastgroup, m.group()
        if kind in ('c', 'pp', 'nl'):
            line += t.count('\n')
            continue
        if kind == 's':
            if joined:
                out[-1][1] += t[1:-1]
            else:
                out.append([line, t[1:-1], [s[0] for s in stack], stack[-1][1] if stack else 0])
            joined = True
            continue
        joined = False
        if kind == 'id':
            ident = t
            continue
        if t == '(':
            stack.append([ident or '', 0])
        elif t in '{[':
            stack.append(['', 0] if not stack or t == '[' else ['{' + stack[-1][0], 0])
        elif t in ')}]' and stack:
            stack.pop()
        elif t == ',' and stack:
            stack[-1][1] += 1
        ident = None
    return out


def files():
    out = []
    for pat in SCOPE:
        out += sorted(os.path.relpath(p, ROOT) for p in glob.glob(os.path.join(ROOT, pat)))
    return [f for f in out if f not in NOT_GUI]


def looks_like_text(s, calls):
    bare = re.sub(r'%[-+ #0-9.*]*(hh|h|ll|l|z)?[a-zA-Z%]|\\x[0-9a-fA-F]{2}|\\u[0-9a-fA-F]{4}|\\.', ' ', s)
    if not re.search(r'[A-Za-z]{2}', bare):
        return False
    if calls and DRAWS.search(calls[-1]):
        return True
    return bool(re.search(r'[A-Za-z]{2,}[,.:]? +[A-Za-z(]|^\W*[A-Z][a-z]', bare.strip()))


def scan():
    marked, loose = [], []
    for name in files():
        for line, s, calls, arg in literals(os.path.join(ROOT, name)):
            inner = calls[-1] if calls else ''
            if inner in MARK and arg in MARK[inner]:
                ctx = ''
                marked.append((name, line, ctx, s, inner, arg))
            elif inner == 'trc' and arg == 0:
                marked.append((name, line, None, s, inner, arg))
            elif inner and QUIET.match(inner):
                continue
            elif looks_like_text(s, calls):
                loose.append((name, line, s))
    # a trc's context belongs to the text after it; a trn's two texts belong together
    keys, ctx, one = {}, '', None
    for name, line, c, s, fn, arg in marked:
        if c is None:
            ctx = s
            continue
        if fn != 'trc' or arg != 1:                                    # (a trc whose text is not a literal: its context ends there)
            ctx = ''
        if fn == 'trn' and arg == 0:
            one = s
            continue
        key = (ctx, one, s) if fn == 'trn' and arg == 1 else (ctx, s, None)
        keys.setdefault(key, (name, line))
        ctx, one = '', None
    return keys, loose


def unescape(s):
    """A C string literal's contents as text."""
    s = re.sub(r'\\u([0-9a-fA-F]{4})', lambda m: chr(int(m.group(1), 16)), s)
    raw = re.sub(rb'\\(x[0-9a-fA-F]{1,2}|.)', lambda m: bytes([int(m.group(1)[1:], 16)]) if m.group(1)[:1] == b'x' else
                 {b'n': b'\n', b't': b'\t', b'r': b'\r', b'0': b'\0'}.get(m.group(1), m.group(1)), s.encode(), flags=re.S)
    return raw.decode()


def conversions(s):
    return [m.group(1) + m.group(2) for m in re.finditer(r'%(?![% ]|[.,)](?:\s|$))[-+ #0-9.\']*(\*?(?:hh|h|ll|l|z)?)([a-zA-Z])', s.replace('%%', ''))]


def read_lang(path):
    table, bad = {}, []
    q = r'"((?:\\.|[^"\\])*)"'
    line_re = re.compile(r'^(\w*)\s*' + q + r'(?:\s+' + q + r')?\s*=\s*' + q + r'(?:\s+' + q + r')?\s*$')
    with open(path, encoding='utf-8') as f:
        for no, line in enumerate(f, 1):
            line = line.strip()
            if not line or line[0] in '#@':
                continue
            m = line_re.match(line)
            if not m or (m.group(3) is None) != (m.group(5) is None):
                bad.append('%s:%d: not a translation line' % (path, no))
                continue
            ctx, one, many, val, vmany = (unescape(g) if g else g for g in m.groups())
            ctx = ctx or ''
            if not val or (many and not vmany):                        # not translated yet (--new)
                continue
            if conversions(one) != conversions(val or '') or (many and conversions(many) != conversions(vmany)):
                bad.append('%s:%d: the %% conversions differ' % (path, no))
            if (ctx, one, many) in table:
                bad.append('%s:%d: twice' % (path, no))
            table[(ctx, one, many)] = val
    return table, bad


def new_language(code, name):
    """data/lang/<code>/ laid out like the Estonian one, the translations empty; texts it does not hold go into common.lang."""
    folder = os.path.join(ROOT, 'data', 'lang', code)
    if not re.fullmatch(r'[A-Za-z_-]{1,15}', code) or code in ('en', 'xx'):
        sys.exit('not a code for a new language: %r (letters, _ and -; not en or xx)' % code)
    if os.path.exists(folder):
        sys.exit('%s is there already' % os.path.relpath(folder, ROOT))
    model = os.path.join(ROOT, 'data', 'lang', 'et')
    q = r'"(?:\\.|[^"\\])*"'
    line_re = re.compile(r'^((?:\w+\s+)?' + q + r'(?:\s+' + q + r')?)\s*=')
    have, files = set(), {}
    for path in sorted(glob.glob(os.path.join(model, '*.lang'))):
        part = os.path.basename(path)
        out = ['# MellaGUI: %s, %s' % (name, part[:-len('.lang')])]
        if part == 'common.lang':
            out += ['# Fill in the right side of the lines (format: src/lang.h; check: tools/i18n.py).', '@name = %s' % name]
        out.append('')
        have |= set(read_lang(path)[0])
        with open(path, encoding='utf-8') as f:
            for line in f:
                m = line_re.match(line.strip())
                if m:
                    two = len(re.findall(q, re.sub(r'^\w+\s+', '', m.group(1)))) == 2
                    out.append('%s = ""%s' % (m.group(1), ' ""' if two else ''))
        files[part] = out
    esc = lambda s: s.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\t', '\\t')
    for ctx, one, many in scan()[0]:
        k = (ctx, unescape(one), unescape(many) if many else None)
        if k not in have:
            have.add(k)
            head = (ctx + ' ' if ctx else '') + ' '.join('"%s"' % esc(s) for s in k[1:] if s is not None)
            files['common.lang'].append('%s = ""%s' % (head, ' ""' if many else ''))
    os.makedirs(folder)
    for part, out in files.items():
        with open(os.path.join(folder, part), 'w', encoding='utf-8') as f:
            f.write('\n'.join(out) + '\n')
    print('%s: %d files, %d texts to translate' % (os.path.relpath(folder, ROOT), len(files), sum(' = ""' in l for o in files.values() for l in o)))
    return 0


def notext():
    if not os.path.exists(NOTEXT):
        return set()
    with open(NOTEXT, encoding='utf-8') as f:
        return {tuple(l.rstrip('\n').split('\t', 1)) for l in f if '\t' in l and not l.startswith('#')}


def main():
    if '--new' in sys.argv:
        args = sys.argv[sys.argv.index('--new') + 1:]
        if not 1 <= len(args) <= 2:
            sys.exit('usage: tools/i18n.py --new CODE [NAME]')
        return new_language(args[0], args[-1])
    keys, loose = scan()
    skip = notext()
    loose = [(f, l, s) for f, l, s in loose if (f, '"%s"' % s) not in skip]
    if '--keys' in sys.argv:
        for (ctx, one, many), (name, line) in keys.items():
            print('%s:%d\t%s"%s"%s' % (name, line, ctx + ' ' if ctx else '', one, ' "%s"' % many if many else ''))
        return 0
    if '--candidates' in sys.argv:
        for f, l, s in loose:
            print('%s:%d\t"%s"' % (f, l, s))
        return 0
    problems = ['%s:%d: text that is not marked: "%s"' % x for x in loose]
    wanted = {(c, unescape(o), unescape(m) if m else None): at for (c, o, m), at in keys.items()}
    for folder in sorted(glob.glob(os.path.join(ROOT, 'data', 'lang', '*', ''))):
        table, rel = {}, os.path.relpath(folder, ROOT)
        if not os.path.exists(os.path.join(folder, 'common.lang')):
            problems.append('%s: no common.lang' % rel)
        for path in sorted(glob.glob(folder + '*.lang')):
            more, bad = read_lang(path)
            problems += bad
            problems += ['%s: "%s" is in another file of this language too' % (os.path.relpath(path, ROOT), k[1]) for k in more if k in table]
            table.update(more)
        problems += ['%s: no translation of "%s" (%s:%d)' % (rel, k[1], *at) for k, at in wanted.items() if k not in table]
    for p in problems:
        print(p)
    print('%d marked texts, %d problem(s)' % (len(wanted), len(problems)))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
