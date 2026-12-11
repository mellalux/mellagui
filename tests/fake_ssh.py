#!/usr/bin/env python3
"""A stand-in for `ssh -s ... sftp` ($MELLAGUI_SSH): the SFTP protocol version 3, as much as playing a file and reading folders needs (init, open,
fstat, read, close, opendir, readdir, stat, lstat).

The folder $FAKE_SFTP_ROOT is the root of the "server". $FAKE_SFTP_PASS: a login without that password (asked through $SSH_ASKPASS, as ssh does) fails.
$FAKE_SSH_LOG: the arguments of every start and every file opened are appended there.
"""
import os
import struct
import subprocess
import sys

root = os.environ.get('FAKE_SFTP_ROOT', '')


def log(text):
    if os.environ.get('FAKE_SSH_LOG'):
        with open(os.environ['FAKE_SSH_LOG'], 'a') as f:
            f.write(text + '\n')


log('args ' + ' '.join(sys.argv[1:]))
want = os.environ.get('FAKE_SFTP_PASS')
if want is not None:
    ask = os.environ.get('SSH_ASKPASS')
    got = subprocess.run([ask, 'password:'], capture_output=True, text=True, timeout=10).stdout.rstrip('\n') if ask else ''
    if got != want:
        sys.stderr.write('me@host: Permission denied (publickey,password).\n')
        sys.exit(255)
    log('password ok')


def read(n):
    data = b''
    while len(data) < n:
        x = os.read(0, n - len(data))
        if not x:
            sys.exit(0)
        data += x
    return data


def send(kind, body):
    data = struct.pack('>IB', len(body) + 1, kind) + body
    while data:
        data = data[os.write(1, data):]


def status(ident, code):
    send(101, struct.pack('>III', ident, code, 0) + struct.pack('>I', 0))


def attrs(st):
    """size, permissions and times (flags 1 | 4 | 8)"""
    return struct.pack('>IQIII', 1 | 4 | 8, st.st_size, st.st_mode & 0xffffffff, int(st.st_atime), int(st.st_mtime))


def local(arg):
    return os.path.join(root, os.path.normpath('/' + arg.decode().lstrip('/')).lstrip('/'))


files = {}
dirs = {}
ndirs = 0
while True:
    n, kind = struct.unpack('>IB', read(5))
    body = read(n - 1)
    if kind == 1:
        send(2, struct.pack('>I', 3))
        continue
    ident = struct.unpack('>I', body[:4])[0]
    length = struct.unpack('>I', body[4:8])[0]
    arg = body[8:8 + length]
    if kind == 3:
        path = os.path.normpath('/' + arg.decode().lstrip('/'))
        log('open ' + path)
        try:
            h = b'h%d' % len(files)
            files[h] = open(os.path.join(root, path.lstrip('/')), 'rb')
            send(102, struct.pack('>II', ident, len(h)) + h)
        except OSError:
            status(ident, 2)
    elif kind == 8:
        send(105, struct.pack('>IIQ', ident, 1, os.fstat(files[arg].fileno()).st_size))
    elif kind == 5:
        off, want_n = struct.unpack('>QI', body[8 + length:20 + length])
        data = os.pread(files[arg].fileno(), want_n, off)
        if data:
            send(103, struct.pack('>II', ident, len(data)) + data)
        else:
            status(ident, 1)
    elif kind == 4:
        if arg in files:
            files.pop(arg).close()
        else:
            dirs.pop(arg, None)
        status(ident, 0)
    elif kind == 11:                                        # opendir
        path = local(arg)
        log('opendir ' + os.path.normpath('/' + arg.decode().lstrip('/')))
        if os.environ.get('FAKE_SSH_DOWN'):
            sys.stderr.write('ssh: connect to host host port 22: No route to host\n')
            sys.exit(255)
        if not os.path.isdir(path):
            status(ident, 2)
            continue
        ndirs += 1
        h = b'd%d' % ndirs
        dirs[h] = ['.', '..'] + sorted(os.listdir(path))
        dirs[h + b'@'] = path
        send(102, struct.pack('>II', ident, len(h)) + h)
    elif kind == 12:                                        # readdir: three names a message
        names, base = dirs.get(arg), dirs.get(arg + b'@')
        if not names:
            status(ident, 1)
            continue
        part, dirs[arg] = names[:3], names[3:]
        body = struct.pack('>II', ident, len(part))
        for nm in part:
            st = os.lstat(os.path.join(base, nm))
            b = nm.encode()
            long_name = (('d' if os.path.isdir(os.path.join(base, nm)) and not os.path.islink(os.path.join(base, nm)) else
                          'l' if os.path.islink(os.path.join(base, nm)) else '-') + 'rw-r--r-- 1 me me 0 Jan 1 00:00 ' + nm).encode()
            body += struct.pack('>I', len(b)) + b + struct.pack('>I', len(long_name)) + long_name + attrs(st)
        send(104, body)
    elif kind in (7, 17):                                   # lstat, stat
        try:
            st = os.lstat(local(arg)) if kind == 7 else os.stat(local(arg))
            send(105, struct.pack('>I', ident) + attrs(st))
        except OSError:
            status(ident, 2)
    else:
        status(ident, 8)
