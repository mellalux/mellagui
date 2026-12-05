#!/usr/bin/env python3
"""A stand-in for sudo in mellagui-server's tests:  fake_sudo.py -S -k -p PROMPT -- PROGRAM [ARG ...]

Reads one line of its standard input (and not a byte more) and runs PROGRAM when it is $FAKE_SUDO_PASSWORD ("secret"); else it says what sudo says
and waits for another try until its input ends. $FAKE_SUDO_NOPASSWD: asks nothing and reads nothing (a NOPASSWD rule). The arguments are appended to
$FAKE_SUDO_LOG."""
import os, sys

args = sys.argv[1:]
if os.environ.get('FAKE_SUDO_LOG'):
    with open(os.environ['FAKE_SUDO_LOG'], 'a') as f:
        f.write(' '.join(args) + '\n')
rest = args[args.index('--') + 1:]


def line():
    got = b''
    while True:
        c = os.read(0, 1)
        if not c:
            return None
        if c == b'\n':
            return got.decode()
        got += c


if not os.environ.get('FAKE_SUDO_NOPASSWD'):
    if line() != os.environ.get('FAKE_SUDO_PASSWORD', 'secret'):
        os.write(2, b'Password: sudo: Authentication failed, try again.\n')
        while line() is not None:
            pass
        sys.exit(1)
os.execv(rest[0], rest)
