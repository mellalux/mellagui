#!/usr/bin/env python3
"""A small SMTP server for the tests of mellagui-mail (client/smtp.c): plain TCP on 127.0.0.1, EHLO, AUTH PLAIN / LOGIN, MAIL FROM, RCPT TO, DATA, RSET, QUIT.
Every message it takes is written to $FAKE_SMTP_DIR as N.eml (the message, dot-stuffing undone, LF line ends kept as sent: CRLF) and N.env (the envelope: the sender
and the receivers, one per line). Every command line goes to $FAKE_SMTP_LOG (the secrets of AUTH as ***).

    fake_smtp.py PORT_FILE            listens on a free port, writes the port into PORT_FILE and serves until it is killed

    FAKE_SMTP_USER / FAKE_SMTP_PASS   who may log in (default test / secret)
    FAKE_SMTP_NOAUTH=1                no AUTH offered (and none needed)
    FAKE_SMTP_LOGINONLY=1             AUTH LOGIN only, no PLAIN
    FAKE_SMTP_REJECT=addr             RCPT TO that address is refused with 550
    FAKE_SMTP_CHUNK=N                 answers go out N bytes at a time
"""
import base64
import os
import socketserver
import sys
import time

USER = os.environ.get('FAKE_SMTP_USER', 'test')
PASS = os.environ.get('FAKE_SMTP_PASS', 'secret')
DIR = os.environ.get('FAKE_SMTP_DIR')
LOG = os.environ.get('FAKE_SMTP_LOG')
CHUNK = int(os.environ.get('FAKE_SMTP_CHUNK', '0'))
COUNT = [0]


def log(s):
    if LOG:
        with open(LOG, 'a') as f:
            f.write(s + '\n')


class H(socketserver.StreamRequestHandler):
    def say(self, s):
        d = s.encode()
        if CHUNK:
            for i in range(0, len(d), CHUNK):
                self.wfile.write(d[i:i + CHUNK])
                self.wfile.flush()
                time.sleep(0.001)
        else:
            self.wfile.write(d)
            self.wfile.flush()

    def line(self):
        l = self.rfile.readline()
        return l.decode('utf-8', 'replace').rstrip('\r\n') if l else None

    def handle(self):
        self.say('220 fake.example ESMTP ready\r\n')
        authed = bool(os.environ.get('FAKE_SMTP_NOAUTH'))
        sender, rcpts = None, []
        while True:
            l = self.line()
            if l is None:
                return
            verb = l.split(' ', 1)[0].upper()
            log('AUTH ***' if verb == 'AUTH' else l)
            if verb == 'EHLO':
                out = '250-fake.example\r\n250-8BITMIME\r\n'
                if not os.environ.get('FAKE_SMTP_NOAUTH'):
                    out += '250-AUTH %s\r\n' % ('XOAUTH2' if os.environ.get('FAKE_SMTP_OAUTH') else 'LOGIN' if os.environ.get('FAKE_SMTP_LOGINONLY') else 'PLAIN LOGIN')
                self.say(out + '250 SIZE 10240000\r\n')
            elif verb == 'AUTH':
                parts = l.split(' ')
                mech = parts[1].upper() if len(parts) > 1 else ''
                if mech == 'XOAUTH2' and len(parts) > 2 and os.environ.get('FAKE_SMTP_OAUTH'):
                    try:
                        f = base64.b64decode(parts[2]).decode().split('\x01')
                        u, p = f[0][len('user='):], f[1][len('auth=Bearer '):]
                    except Exception:
                        self.say('501 bad\r\n')
                        continue
                    if u == USER and p in os.environ['FAKE_SMTP_OAUTH'].split(','):
                        authed = True
                        log('XOAUTH2 ok ' + p)
                        self.say('235 2.7.0 welcome\r\n')
                    else:
                        self.say('535 5.7.8 token refused\r\n')
                    continue
                if mech == 'PLAIN' and len(parts) > 2 and not os.environ.get('FAKE_SMTP_LOGINONLY'):
                    try:
                        _, u, p = base64.b64decode(parts[2]).decode().split('\0')
                    except Exception:
                        self.say('501 bad\r\n')
                        continue
                elif mech == 'LOGIN':
                    self.say('334 ' + base64.b64encode(b'Username:').decode() + '\r\n')
                    u = base64.b64decode(self.line() or '').decode()
                    self.say('334 ' + base64.b64encode(b'Password:').decode() + '\r\n')
                    p = base64.b64decode(self.line() or '').decode()
                else:
                    self.say('504 no such mechanism\r\n')
                    continue
                if u == USER and p == PASS:
                    authed = True
                    self.say('235 2.7.0 welcome\r\n')
                else:
                    self.say('535 5.7.8 authentication failed\r\n')
            elif verb == 'MAIL':
                if not authed:
                    self.say('530 5.7.0 authentication required\r\n')
                    continue
                sender = l.split(':', 1)[1].strip().strip('<>')
                rcpts = []
                self.say('250 ok\r\n')
            elif verb == 'RCPT':
                a = l.split(':', 1)[1].strip().strip('<>')
                if a == os.environ.get('FAKE_SMTP_REJECT'):
                    self.say('550 5.1.1 no such user\r\n')
                else:
                    rcpts.append(a)
                    self.say('250 ok\r\n')
            elif verb == 'DATA':
                if not rcpts:
                    self.say('503 need RCPT first\r\n')
                    continue
                self.say('354 end with <CRLF>.<CRLF>\r\n')
                body = []
                while True:
                    d = self.rfile.readline()
                    if not d:
                        return
                    if d in (b'.\r\n', b'.\n'):
                        break
                    if d.startswith(b'..'):
                        d = d[1:]
                    body.append(d)
                COUNT[0] += 1
                if DIR:
                    n = len([x for x in os.listdir(DIR) if x.endswith('.eml')]) + 1
                    with open(os.path.join(DIR, '%d.eml' % n), 'wb') as f:
                        f.write(b''.join(body))
                    with open(os.path.join(DIR, '%d.env' % n), 'w') as f:
                        f.write(sender + '\n' + '\n'.join(rcpts) + '\n')
                self.say('250 2.0.0 queued\r\n')
                sender, rcpts = None, []
            elif verb == 'RSET':
                sender, rcpts = None, []
                self.say('250 ok\r\n')
            elif verb == 'NOOP':
                self.say('250 ok\r\n')
            elif verb == 'QUIT':
                self.say('221 bye\r\n')
                return
            else:
                self.say('500 what\r\n')


class S(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


if __name__ == '__main__':
    srv = S(('127.0.0.1', 0), H)
    with open(sys.argv[1], 'w') as f:
        f.write(str(srv.server_address[1]))
    srv.serve_forever()
