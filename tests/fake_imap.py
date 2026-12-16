#!/usr/bin/env python3
"""A small IMAP4rev1 server for the tests of mellagui-mail (client/imap.c): plain TCP on 127.0.0.1, a few folders with a few messages, enough of the
protocol for a mail client (CAPABILITY, LOGIN, AUTHENTICATE PLAIN, LIST, STATUS, SELECT / EXAMINE, [UID] FETCH, [UID] STORE, [UID] COPY / MOVE, EXPUNGE,
NOOP, LOGOUT). Every command line it gets is appended to $FAKE_IMAP_LOG (the password of a LOGIN / AUTHENTICATE as ***).

    fake_imap.py PORT_FILE            listens on a free port, writes the port into PORT_FILE and serves until it is killed

The mailbox lives in memory and is shared by the connections. Environment:
    FAKE_IMAP_USER / FAKE_IMAP_PASS   who may log in (default test / secret)
    FAKE_IMAP_LOG                     the log file
    FAKE_IMAP_COUNT                   the number of messages in INBOX (default 6; the extra ones are small generated ones)
    FAKE_IMAP_NOMOVE=1                no MOVE capability (the client has to COPY, flag and expunge)
    FAKE_IMAP_LOGINONLY=1             no AUTH=PLAIN (LOGIN is the only way)
    FAKE_IMAP_OAUTH=tok1,tok2         only AUTH=XOAUTH2, and only with one of these access tokens (the log shows which: XOAUTH2 ok TOKEN)
    FAKE_IMAP_CHUNK=N                 the answers go out N bytes at a time (a client that cuts reads anywhere)
    FAKE_IMAP_DROP_AFTER=N            the connection is closed after the Nth command (a line that dies)
    FAKE_IMAP_DELIVER=DIR             new mail: a file put into DIR goes into INBOX at the next NOOP, or at once during IDLE
    FAKE_IMAP_NOIDLE=1                no IDLE capability
    FAKE_IMAP_FOLDERS=A,A/b,C         more empty folders (the delimiter is /)
    FAKE_IMAP_NO_SPECIAL=1            LIST says of no folder that it is Sent, Trash, Drafts or Junk
    FAKE_IMAP_DELAY_MS=N              every command waits N ms before it is answered (a server that is far away)
"""
import base64
import os
import select
import email
import email.policy
import re
import socket
import socketserver
import sys
import threading
import time

USER = os.environ.get('FAKE_IMAP_USER', 'test')
PASS = os.environ.get('FAKE_IMAP_PASS', 'secret')
LOG = os.environ.get('FAKE_IMAP_LOG')
COUNT = int(os.environ.get('FAKE_IMAP_COUNT', '6'))
CHUNK = int(os.environ.get('FAKE_IMAP_CHUNK', '0'))
DROP_AFTER = int(os.environ.get('FAKE_IMAP_DROP_AFTER', '0'))
DELAY = int(os.environ.get('FAKE_IMAP_DELAY_MS', '0')) / 1000
LOCK = threading.RLock()


def unutf7(s):
    def part(m):
        if not m.group(1):
            return '&'
        b = m.group(1).replace(',', '/')
        return base64.b64decode(b + '=' * (-len(b) % 4)).decode('utf-16-be')
    return re.sub(r'&([^-]*)-', part, s)


def utf7(s):
    out, run = '', ''
    def flush():
        nonlocal out, run
        if run:
            b = base64.b64encode(run.encode('utf-16-be')).decode().rstrip('=').replace('/', ',')
            out += '&' + b + '-'
            run = ''
    for ch in s:
        if 0x20 <= ord(ch) < 0x7f:
            flush()
            out += '&-' if ch == '&' else ch
        else:
            run += ch
    flush()
    return out


def msg(frm, to, subject, body, date='Tue, 1 Jul 2003 10:52:37 +0200', extra='', mid=None):
    h = 'From: %s\r\nTo: %s\r\nSubject: %s\r\nDate: %s\r\nMessage-ID: <%s>\r\n%s' % (frm, to, subject, date, mid or str(abs(hash(subject)) % 10**8) + '@fake', extra)
    return (h + '\r\n' + body).encode('latin-1', 'replace') if isinstance(body, str) else (h + '\r\n').encode() + body


PLAIN = msg('Anne <anne@example.com>', 'test@example.com', 'Hello there', 'Hi!\r\nSecond line.\r\n',
            extra='MIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\n')
ESTONIAN = msg('=?utf-8?Q?J=C3=B5e_K=C3=A4rner?= <joe@example.ee>', 'test@example.com', '=?utf-8?B?VMOkbmF2YSDDtcOldSDDvGxlc2FuZGU=?=',
               'Tere!\r\n\u00e4\u00f5\u00f6\u00fc\r\n'.encode('utf-8'), date='Wed, 2 Jul 2003 09:00:00 +0300',
               extra='Content-Type: text/plain; charset=utf-8\r\nContent-Transfer-Encoding: 8bit\r\n')
MIXED = msg('Bob <bob@example.org>', 'test@example.com', 'Report with attachment',
            '--XX\r\nContent-Type: multipart/alternative; boundary=YY\r\n\r\n--YY\r\nContent-Type: text/plain; charset=windows-1257\r\n'
            'Content-Transfer-Encoding: quoted-printable\r\n\r\nK=E4=E4rid on k=F5ik.\r\n--YY\r\nContent-Type: text/html; charset=utf-8\r\n\r\n<p>K\xc3\xa4\xc3\xa4rid</p>\r\n--YY--\r\n'
            '--XX\r\nContent-Type: application/pdf; name="report.pdf"\r\nContent-Disposition: attachment; filename="report.pdf"\r\n'
            'Content-Transfer-Encoding: base64\r\n\r\nJVBERi0xLjQK\r\n--XX--\r\n',
            date='Thu, 3 Jul 2003 12:00:00 +0000', extra='MIME-Version: 1.0\r\nContent-Type: multipart/mixed; boundary=XX\r\n')
HTML = msg('News <news@example.net>', 'test@example.com', 'Only HTML', '<html><body><h1>Title</h1><p>Some <b>bold</b> text &amp; more.</p></body></html>\r\n',
           date='Fri, 4 Jul 2003 08:30:00 +0000', extra='Content-Type: text/html; charset=utf-8\r\n')


def fresh():
    inbox = [dict(raw=PLAIN, flags={'\\Seen'}), dict(raw=ESTONIAN, flags=set()), dict(raw=MIXED, flags=set()), dict(raw=HTML, flags={'\\Seen', '\\Flagged'})]
    for i in range(len(inbox), COUNT):
        inbox.append(dict(raw=msg('Gen <gen%d@example.com>' % i, 'test@example.com', 'Generated %d' % i, 'Body of message %d.\r\n' % i,
                                  date='Sat, 5 Jul 2003 %02d:00:00 +0000' % (i % 24)), flags=set()))
    if os.environ.get('FAKE_IMAP_EXTRA'):                  # one more message, from a file
        with open(os.environ['FAKE_IMAP_EXTRA'], 'rb') as f:
            inbox.append(dict(raw=f.read(), flags=set()))
    box = {'INBOX': inbox, 'Sent': [dict(raw=msg('test@example.com', 'anne@example.com', 'Re: Hello there', 'Thanks.\r\n'), flags={'\\Seen'})],
           'Trash': [], 'Drafts': [], 'R\xe4mps': [dict(raw=msg('spam@example.com', 'test@example.com', 'Buy now', 'Cheap.\r\n'), flags=set())]}
    for extra_name in filter(None, os.environ.get('FAKE_IMAP_FOLDERS', '').split(',')):      # more (empty) folders: 'A,A/b' = a folder with one inside
        box.setdefault(extra_name, [])
    if os.environ.get('FAKE_IMAP_NO_DRAFTS'):              # an account where nobody has made the folder yet
        del box['Drafts']
    if os.environ.get('FAKE_IMAP_NO_SENT'):
        del box['Sent']
    for name, lst in box.items():
        for i, m in enumerate(lst):
            m['uid'] = 100 + i
            m['date'] = '17-Jul-1996 02:44:25 -0700'
    return box


BOX = fresh()
NEXT = {k: 100 + len(v) for k, v in BOX.items()}
SPECIAL = {'Sent': '\\Sent', 'Trash': '\\Trash', 'Drafts': '\\Drafts', 'R\xe4mps': '\\Junk'}
if os.environ.get('FAKE_IMAP_NO_SPECIAL'):
    SPECIAL = {}
VALIDITY = 3857529045


def log(line):
    if LOG:
        with open(LOG, 'a') as f:
            f.write(line + '\n')


def deliver():
    d = os.environ.get('FAKE_IMAP_DELIVER')
    for name in sorted(os.listdir(d)) if d else []:
        if name.endswith('.eml'):
            with open(os.path.join(d, name), 'rb') as f:
                BOX['INBOX'].append(dict(raw=f.read(), flags=set(), uid=NEXT['INBOX'], date='17-Jul-1996 02:44:25 -0700'))
            NEXT['INBOX'] += 1
            os.unlink(os.path.join(d, name))


def seqset(spec, top):
    out = []
    for part in spec.split(','):
        a, _, b = part.partition(':')
        lo = top if a == '*' else int(a)
        hi = (top if b == '*' else int(b)) if b else lo
        if lo > hi:
            lo, hi = hi, lo
        out.append((lo, hi))
    return out


def searchable(raw):
    """What a server looks through: the headers' words and the text parts, decoded, in lower case."""
    m = email.message_from_bytes(raw, policy=email.policy.default)
    out = [str(v) for v in m.values()]
    for part in m.walk():
        if part.get_content_maintype() == 'text':
            try:
                out.append(part.get_content())
            except (LookupError, ValueError):
                out.append(part.get_payload(decode=True).decode('latin-1'))
    return ' '.join(out).lower()


class H(socketserver.StreamRequestHandler):
    def out(self, data):
        if isinstance(data, str):
            data = data.encode('utf-8')
        if CHUNK:
            for i in range(0, len(data), CHUNK):
                self.wfile.write(data[i:i + CHUNK])
                self.wfile.flush()
                time.sleep(0.001)
        else:
            self.wfile.write(data)
            self.wfile.flush()

    def caps(self):
        c = 'IMAP4rev1 UIDPLUS LITERAL+ ' + ('AUTH=XOAUTH2 ' if os.environ.get('FAKE_IMAP_OAUTH') else '' if os.environ.get('FAKE_IMAP_LOGINONLY') else 'AUTH=PLAIN ') + ('' if os.environ.get('FAKE_IMAP_NOMOVE') else 'MOVE ') + ('' if os.environ.get('FAKE_IMAP_NOIDLE') else 'IDLE ')
        return c.strip()

    def handle(self):
        self.user = None
        self.sel = None
        self.ro = False
        self.out('* OK [CAPABILITY %s] fake imap ready\r\n' % self.caps())
        n = 0
        while True:
            line = self.rfile.readline()
            if not line:
                return
            line = line.decode('utf-8', 'replace').rstrip('\r\n')
            n += 1
            if DROP_AFTER and n > DROP_AFTER:
                return
            tag, _, rest = line.partition(' ')
            verb, _, args = rest.partition(' ')
            verb = verb.upper()
            if verb in ('LOGIN', 'AUTHENTICATE'):
                log('%s %s ***' % (tag, verb))
            else:
                log(line)
            if verb == 'IDLE' and self.sel:                     # (outside the lock: the others go on while this one waits)
                done = self.idle(tag)
                if done:
                    self.out(done)
                    continue
                return
            if DELAY:
                time.sleep(DELAY)
            with LOCK:
                try:
                    done = self.dispatch(tag, verb, args)
                except Exception as e:                           # (a bug here is a BAD, not a dead server)
                    done = '%s BAD %s: %r\r\n' % (tag, verb, e)
            if done == 'BYE':
                return
            if done:
                self.out(done)

    def idle(self, tag):
        self.out('+ idling\r\n')
        have = len(BOX[self.sel])
        try:
            while not select.select([self.connection], [], [], 0.05)[0]:
                with LOCK:
                    deliver()
                    n = len(BOX[self.sel])
                if n != have:
                    have = n
                    self.out('* %d EXISTS\r\n' % n)
            word = self.rfile.readline().strip().upper()
        except OSError:
            return None
        return '%s OK idle done\r\n' % tag if word == b'DONE' else None

    # ---- commands ----
    def dispatch(self, tag, verb, args):
        if verb == 'CAPABILITY':
            return '* CAPABILITY %s\r\n%s OK done\r\n' % (self.caps(), tag)
        if verb == 'NOOP':
            deliver()
            return '* %d EXISTS\r\n%s OK noop\r\n' % (len(BOX[self.sel]), tag) if self.sel else '%s OK noop\r\n' % tag
        if verb == 'LOGOUT':
            self.out('* BYE bye\r\n%s OK logout\r\n' % tag)
            return 'BYE'
        if verb == 'LOGIN':
            m = re.match(r'"((?:[^"\\]|\\.)*)" "((?:[^"\\]|\\.)*)"$', args)
            if m and m.group(1) == USER and m.group(2) == PASS:
                self.user = USER
                return '%s OK [CAPABILITY %s] logged in\r\n' % (tag, self.caps())
            return '%s NO [AUTHENTICATIONFAILED] wrong user or password\r\n' % tag
        if verb == 'AUTHENTICATE' and args.upper() == 'XOAUTH2':
            self.out('+ \r\n')
            resp = self.rfile.readline().decode().strip()
            try:
                parts = base64.b64decode(resp).decode('utf-8').split('\x01')
                u, tok = parts[0][len('user='):], parts[1][len('auth=Bearer '):]
            except Exception:
                return '%s BAD bad response\r\n' % tag
            if u == USER and tok in os.environ.get('FAKE_IMAP_OAUTH', '').split(','):
                log('XOAUTH2 ok ' + tok)
                self.user = u
                return '%s OK [CAPABILITY %s] logged in\r\n' % (tag, self.caps())
            log('XOAUTH2 refused ' + tok)
            return '%s NO [AUTHENTICATIONFAILED] token refused\r\n' % tag
        if verb == 'AUTHENTICATE':
            self.out('+ \r\n')
            resp = self.rfile.readline().decode().strip()
            try:
                _, u, p = base64.b64decode(resp).decode('utf-8').split('\0')
            except Exception:
                return '%s BAD bad response\r\n' % tag
            if u == USER and p == PASS:
                self.user = u
                return '%s OK [CAPABILITY %s] logged in\r\n' % (tag, self.caps())
            return '%s NO [AUTHENTICATIONFAILED] wrong user or password\r\n' % tag
        if not self.user:
            return '%s BAD log in first\r\n' % tag
        if verb == 'UID' and args.upper() == 'SEARCH UNSEEN' and self.sel:
            return '* SEARCH%s\r\n%s OK search done\r\n' % (''.join(' %d' % x['uid'] for x in BOX[self.sel] if '\\Seen' not in x['flags']), tag)
        if verb == 'UID' and args.upper().startswith('SEARCH '):
            if not self.sel:
                return '%s BAD bad SEARCH\r\n' % tag
            import email, email.utils
            toks = re.findall(r'"[^"]*"|\{\d+\+?\}|\S+', re.sub(r'^SEARCH (CHARSET UTF-8 )?', '', args, flags=re.I))
            crit = []                                                   # (key, value)
            k = 0
            while k < len(toks):
                key = toks[k].upper()
                if key in ('FROM', 'TO', 'CC', 'SUBJECT', 'TEXT'):
                    v = toks[k + 1]
                    if v.startswith('{'):
                        self.out('+ Ready for literal data\r\n')
                        v = self.rfile.read(int(v[1:].rstrip('+}'))).decode('utf-8')
                        rest = self.rfile.readline().decode('utf-8', 'replace').split()      # (the rest of the command after the literal)
                        toks[k + 2:k + 2] = rest
                    else:
                        v = v.strip('"')
                    crit.append((key, v.lower()))
                    k += 2
                elif key == 'OR' and toks[k + 1].upper() == 'HEADER' and toks[k + 4].upper() == 'HEADER':      # OR HEADER a "x" HEADER b "y"
                    crit.append(('ORHDR', [(toks[k + 2].lower(), toks[k + 3].strip('"').lower()), (toks[k + 5].lower(), toks[k + 6].strip('"').lower())]))
                    k += 7
                elif key == 'HEADER':
                    crit.append(('ORHDR', [(toks[k + 1].lower(), toks[k + 2].strip('"').lower())]))
                    k += 3
                elif key in ('SINCE', 'BEFORE'):
                    import datetime
                    crit.append((key, datetime.datetime.strptime(toks[k + 1], '%d-%b-%Y').date()))
                    k += 2
                else:
                    crit.append((key, None))
                    k += 1
            found = []
            for x in BOX[self.sel]:
                msg = email.message_from_bytes(x['raw'] if isinstance(x['raw'], bytes) else x['raw'].encode('utf-8', 'replace'))
                ok = True
                for key, v in crit:
                    if key == 'TEXT':
                        ok = ok and v in searchable(x['raw'])
                    elif key in ('FROM', 'TO', 'CC', 'SUBJECT'):
                        ok = ok and v in str(msg.get(key.title(), '')).lower()
                    elif key in ('SINCE', 'BEFORE'):
                        d = email.utils.parsedate_to_datetime(msg['Date']).date() if msg['Date'] else None
                        ok = ok and d is not None and (d >= v if key == 'SINCE' else d < v)
                    elif key == 'ORHDR':
                        ok = ok and any(val in str(msg.get(h, '')).lower() for h, val in v)
                    elif key == 'UNSEEN':
                        ok = ok and '\\Seen' not in x['flags']
                    elif key == 'SEEN':
                        ok = ok and '\\Seen' in x['flags']
                    elif key == 'FLAGGED':
                        ok = ok and '\\Flagged' in x['flags']
                if ok:
                    found.append(x['uid'])
            return '* SEARCH%s\r\n%s OK search done\r\n' % (''.join(' %d' % u for u in found), tag)
        if verb == 'APPEND':
            m = re.match(r'"?([^" ]+)"? (?:\(([^)]*)\) )?(?:"[^"]*" )?\{(\d+)\+?\}$', args)
            if not m:
                return '%s BAD bad APPEND\r\n' % tag
            name = self.folder(m.group(1))
            if name is None:
                return '%s NO [TRYCREATE] no such folder\r\n' % tag
            n = int(m.group(3))
            self.out('+ Ready for literal data\r\n')
            data = self.rfile.read(n)
            self.rfile.readline()                                # the CRLF that ends the command
            uid = NEXT[name]
            NEXT[name] += 1
            BOX[name].append(dict(raw=data, flags=set((m.group(2) or '').split()), uid=uid, date='12-Dec-2026 12:00:00 +0000'))
            return '%s OK [APPENDUID %d %d] append done\r\n' % (tag, VALIDITY, uid)
        if verb == 'CREATE':
            name = unutf7(args.strip().strip('"'))
            if name in BOX:
                return '%s NO [ALREADYEXISTS] it is there\r\n' % tag
            BOX[name] = []
            NEXT[name] = 100
            return '%s OK create done\r\n' % tag
        if verb == 'RENAME':
            m = re.match(r'"([^"]*)" "([^"]*)"$', args)
            old = self.folder(m.group(1)) if m else None
            if old is None:
                return '%s NO no such folder\r\n' % tag
            new = unutf7(m.group(2))
            for k in [k for k in BOX if k == old or k.startswith(old + '/')]:
                to = new + k[len(old):]
                BOX[to], NEXT[to] = BOX.pop(k), NEXT.pop(k)
            return '%s OK rename done\r\n' % tag
        if verb == 'DELETE':
            old = self.folder(args.strip().strip('"'))
            if old is None:
                return '%s NO no such folder\r\n' % tag
            del BOX[old], NEXT[old]
            return '%s OK delete done\r\n' % tag
        if verb == 'LIST':
            out = ''
            for name in BOX:
                attrs = SPECIAL.get(name, '')
                out += '* LIST (\\HasNoChildren%s) "/" "%s"\r\n' % (' ' + attrs if attrs else '', utf7(name))
            out += '* LIST (\\Noselect \\HasChildren) "/" "[Gone]"\r\n'
            return out + '%s OK list done\r\n' % tag
        if verb == 'STATUS':
            m = re.match(r'(?:"([^"]+)"|([^" ]+)) \(([^)]*)\)', args)
            name = self.folder(m.group(1) or m.group(2)) if m else None
            if name is None:
                return '%s NO no such folder\r\n' % tag
            unseen = sum(1 for x in BOX[name] if '\\Seen' not in x['flags'])
            return '* STATUS "%s" (MESSAGES %d UNSEEN %d UIDNEXT %d)\r\n%s OK done\r\n' % (utf7(name), len(BOX[name]), unseen, NEXT[name], tag)
        if verb in ('SELECT', 'EXAMINE'):
            name = self.folder(args.strip().strip('"'))
            if name is None:
                self.sel = None
                return '%s NO [NONEXISTENT] no such folder\r\n' % tag
            self.sel, self.ro = name, verb == 'EXAMINE'
            unseen = [i + 1 for i, x in enumerate(BOX[name]) if '\\Seen' not in x['flags']]
            return ('* FLAGS (\\Answered \\Flagged \\Deleted \\Seen \\Draft)\r\n* %d EXISTS\r\n* 0 RECENT\r\n* OK [UIDVALIDITY %d] ok\r\n* OK [UIDNEXT %d] next\r\n%s%s OK [%s] done\r\n'
                    % (len(BOX[name]), VALIDITY, NEXT[name], ('* OK [UNSEEN %d] first\r\n' % unseen[0]) if unseen else '', tag, 'READ-ONLY' if self.ro else 'READ-WRITE'))
        if verb == 'CLOSE' or verb == 'UNSELECT':
            self.sel = None
            return '%s OK closed\r\n' % tag
        if verb == 'EXPUNGE':
            return self.expunge(tag, None)
        if verb == 'UID':
            sub, _, rest = args.partition(' ')
            sub = sub.upper()
            if sub == 'EXPUNGE':
                return self.expunge(tag, rest)
            return self.msgcmd(tag, sub, rest, True)
        if verb in ('FETCH', 'STORE', 'COPY'):
            return self.msgcmd(tag, verb, args, False)
        return '%s BAD unknown command\r\n' % tag

    def folder(self, name):
        want = name
        for k in BOX:
            if utf7(k) == want or k == want or (want.upper() == 'INBOX' and k == 'INBOX'):
                return k
        return None

    def pick(self, spec, by_uid):
        lst = BOX[self.sel]
        top = (lst[-1]['uid'] if by_uid else len(lst)) if lst else 0
        out = []
        for lo, hi in seqset(spec, top):
            for i, m in enumerate(lst):
                key = m['uid'] if by_uid else i + 1
                if lo <= key <= hi:
                    out.append((i + 1, m))
        return out

    def msgcmd(self, tag, sub, rest, by_uid):
        if not self.sel:
            return '%s BAD no folder selected\r\n' % tag
        spec, _, items = rest.partition(' ')
        if sub == 'FETCH':
            return self.fetch(tag, spec, items, by_uid)
        if sub == 'STORE':
            m = re.match(r'([+-]?)FLAGS(\.SILENT)? \(?([^)]*)\)?', items)
            sign, silent, fl = m.group(1), m.group(2), set(m.group(3).split())
            out = ''
            for seq, x in self.pick(spec, by_uid):
                x['flags'] = x['flags'] | fl if sign == '+' else x['flags'] - fl if sign == '-' else fl
                if not silent:
                    out += '* %d FETCH (UID %d FLAGS (%s))\r\n' % (seq, x['uid'], ' '.join(sorted(x['flags'])))
            return out + '%s OK store done\r\n' % tag
        if sub in ('COPY', 'MOVE'):
            dest = self.folder(items.strip().strip('"'))
            if dest is None:
                return '%s NO [TRYCREATE] no such folder\r\n' % tag
            picked = self.pick(spec, by_uid)
            for _, x in picked:
                y = dict(x, uid=NEXT[dest], flags=set(x['flags']))
                NEXT[dest] += 1
                BOX[dest].append(y)
            out = ''
            if sub == 'MOVE':
                for seq, x in reversed(picked):
                    out += '* %d EXPUNGE\r\n' % seq
                for _, x in picked:
                    BOX[self.sel].remove(x)
            return out + '%s OK %s done\r\n' % (tag, sub.lower())
        return '%s BAD unknown command\r\n' % tag

    def expunge(self, tag, spec):
        out = ''
        lst = BOX[self.sel]
        gone = [(i + 1, x) for i, x in enumerate(lst) if '\\Deleted' in x['flags']]
        if spec:
            ok = {x['uid'] for _, x in self.pick(spec, True)}
            gone = [g for g in gone if g[1]['uid'] in ok]
        for seq, x in reversed(gone):
            out += '* %d EXPUNGE\r\n' % seq
        for _, x in gone:
            lst.remove(x)
        return out + '%s OK expunge done\r\n' % tag

    def fetch(self, tag, spec, items, by_uid):
        items = items.strip()
        if items.startswith('('):
            items = items[1:-1]
        want = re.findall(r'BODY(?:\.PEEK)?\[[^\]]*\](?:<[0-9.]+>)?|[A-Z0-9.]+', items)
        out = b''
        for seq, x in self.pick(spec, by_uid):
            parts = []
            if by_uid and 'UID' not in want:
                parts.append(b'UID %d' % x['uid'])
            for w in want:
                if w == 'UID':
                    parts.append(b'UID %d' % x['uid'])
                elif w == 'FLAGS':
                    parts.append(('FLAGS (%s)' % ' '.join(sorted(x['flags']))).encode())
                elif w == 'INTERNALDATE':
                    parts.append(('INTERNALDATE "%s"' % x['date']).encode())
                elif w == 'RFC822.SIZE':
                    parts.append(b'RFC822.SIZE %d' % len(x['raw']))
                elif w == 'BODYSTRUCTURE':
                    parts.append(b'BODYSTRUCTURE ' + bodystructure(x['raw']))
                elif w.startswith('BODY'):
                    sec = re.search(r'\[([^\]]*)\]', w).group(1)
                    data = x['raw']
                    cut = re.search(r'<0\.(\d+)>', w)
                    if sec == '' and cut:
                        data = data[:int(cut.group(1))]
                        parts.append(b'BODY[]<0> {%d}\r\n' % len(data) + data)
                        continue
                    if sec.upper().startswith('HEADER.FIELDS'):
                        names = [n.lower() for n in re.search(r'\(([^)]*)\)', sec).group(1).split()]
                        head = data.split(b'\r\n\r\n', 1)[0].decode('latin-1')
                        keep = []
                        for l in head.split('\r\n'):
                            if l[:1] in ' \t' and keep:
                                keep[-1] += '\r\n' + l
                            else:
                                keep.append(l)
                        data = ('\r\n'.join(l for l in keep if l.split(':', 1)[0].lower() in names) + '\r\n\r\n').encode('latin-1')
                    elif re.fullmatch(r'[0-9]+(\.[0-9]+)*', sec):
                        import email, email.policy
                        m = email.message_from_bytes(data, policy=email.policy.compat32)
                        for n_ in sec.split('.'):
                            m = m.get_payload()[int(n_) - 1] if m.is_multipart() else m
                        data = m.get_payload(decode=False).encode('latin-1')
                    elif sec.upper() == 'HEADER':
                        data = data.split(b'\r\n\r\n', 1)[0] + b'\r\n\r\n'
                    elif sec.upper() == 'TEXT':
                        data = data.split(b'\r\n\r\n', 1)[1] if b'\r\n\r\n' in data else b''
                    if not w.startswith('BODY.PEEK') and '\\Seen' not in x['flags']:
                        x['flags'].add('\\Seen')
                        parts.append(('FLAGS (%s)' % ' '.join(sorted(x['flags']))).encode())
                    parts.append(b'BODY[' + sec.encode() + b'] {%d}\r\n' % len(data) + data)
            out += b'* %d FETCH (' % seq + b' '.join(parts) + b')\r\n'
        return out + ('%s OK fetch done\r\n' % tag).encode()


def bodystructure(raw):
    import email, email.policy

    def q(v):
        return 'NIL' if v is None else '"%s"' % str(v).replace('\\', '\\\\').replace('"', '\\"')

    def one(m):
        if m.is_multipart():
            return '(' + ''.join(one(c) for c in m.get_payload()) + ' ' + q(m.get_content_subtype().upper()) + ')'
        params = ' '.join('%s %s' % (q(k.upper()), q(v)) for k, v in m.get_params()[1:]) if m.get_params() else ''
        disp = 'NIL'
        if m.get('Content-Disposition'):
            fn = m.get_filename()
            disp = '(%s %s)' % (q(m.get_content_disposition().upper()), '(%s %s)' % (q('FILENAME'), q(fn)) if fn else 'NIL')
        body = m.get_payload(decode=False)
        enc = (m.get('Content-Transfer-Encoding') or '7BIT').upper()
        main = m.get_content_maintype().upper()
        base = '(%s %s %s NIL NIL %s %d' % (q(main), q(m.get_content_subtype().upper()), '(%s)' % params if params else 'NIL', q(enc), len(body))
        if main == 'TEXT':
            base += ' %d' % (body.count('\n') + 1)
        return base + ' NIL %s NIL)' % disp
    return one(email.message_from_bytes(raw, policy=email.policy.compat32)).encode()


class S(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


if __name__ == '__main__':
    srv = S(('127.0.0.1', int(os.environ.get('FAKE_IMAP_PORT', '0'))), H)
    with open(sys.argv[1], 'w') as f:
        f.write(str(srv.server_address[1]))
    srv.serve_forever()
