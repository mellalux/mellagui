#!/usr/bin/env python3
"""A stand-in for a TV with Google Cast, without TLS: CASTV2 messages over plain TCP.

    fake_cast.py                                    prints "port N", then a line for every order: load TYPE URL, stop, volume X, muted B
    fake_cast.py --relay s_client -quiet -connect IP:PORT     in openssl's place ($MELLAGUI_TV_CAST_OPENSSL): stdin/stdout <-> that address

A loaded address of 127.0.0.1 is fetched like a TV would ("fetched STATUS"); it always says it plays.
"""
import json
import os
import select
import socket
import struct
import subprocess
import sys
import threading
import urllib.request

NS = 'urn:x-cast:com.google.cast.'


def say(*a):
    print(*a, flush=True)


def relay(addr):
    host, port = addr.rsplit(':', 1)
    s = socket.create_connection((host, int(port)))
    while True:
        r, _, _ = select.select([0, s], [], [])
        if 0 in r:
            b = os.read(0, 65536)
            if not b:
                return
            s.sendall(b)
        if s in r:
            b = s.recv(65536)
            if not b:
                return
            while b:
                b = b[os.write(1, b):]


def varint(n):
    out = b''
    while n > 127:
        out += bytes([n & 127 | 128])
        n >>= 7
    return out + bytes([n])


def pack(src, ns, payload):
    m = b'\x08\x00'
    for tag, v in ((0x12, src), (0x1a, 'sender-0'), (0x22, ns)):
        m += bytes([tag]) + varint(len(v)) + v.encode()
    p = json.dumps(payload).encode()
    m += b'\x28\x00\x32' + varint(len(p)) + p
    return struct.pack('>I', len(m)) + m


def unpack(m):
    f, i = {}, 0

    def rd():
        nonlocal i
        v = sh = 0
        while True:
            b = m[i]
            i += 1
            v |= (b & 127) << sh
            sh += 7
            if b < 128:
                return v
    while i < len(m):
        k = rd()
        if k & 7 == 0:
            f[k >> 3] = rd()
        else:
            n = rd()
            f[k >> 3] = m[i:i + n]
            i += n
    return f[4].decode(), json.loads(f[6])


state = {'app': False, 'level': 0.4, 'muted': False}
lock = threading.Lock()


def receiver_status(req):
    apps = [{'appId': 'CC1AD845', 'sessionId': 's1', 'transportId': 't1'}] if state['app'] else []
    return pack('receiver-0', NS + 'receiver', {'type': 'RECEIVER_STATUS', 'requestId': req,
                'status': {'applications': apps, 'volume': {'level': state['level'], 'muted': state['muted']}}})


def fetch(url):
    """the playlist and its first segment"""
    op = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with op.open(url, timeout=5) as r:
        text = r.read().decode()
    seg = next(line for line in text.splitlines() if line and not line.startswith('#'))
    with op.open(url.rsplit('/', 1)[0] + '/' + seg, timeout=5) as r:
        data = r.read()
        kinds = subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'stream=codec_type', '-of', 'csv=p=0', '-'], input=data, capture_output=True,
                               timeout=10).stdout.decode().split()
        say('fetched', r.status, ' '.join(sorted(set(kinds))))


def serve(c):
    buf = b''
    while True:
        b = c.recv(65536)
        if not b:
            return
        buf += b
        while len(buf) >= 4 and len(buf) >= 4 + struct.unpack('>I', buf[:4])[0]:
            n = struct.unpack('>I', buf[:4])[0]
            ns, p = unpack(buf[4:4 + n])
            buf = buf[4 + n:]
            t, req = p.get('type'), p.get('requestId', 0)
            with lock:
                if ns == NS + 'tp.heartbeat' and t == 'PING':
                    c.sendall(pack('receiver-0', ns, {'type': 'PONG'}))
                elif t == 'GET_STATUS':
                    c.sendall(receiver_status(req))
                elif t == 'LAUNCH':
                    state['app'] = True
                    c.sendall(receiver_status(req))
                elif t == 'STOP':
                    say('stop')
                    state['app'] = False
                    c.sendall(receiver_status(req))
                elif t == 'SET_VOLUME':
                    v = p['volume']
                    if 'level' in v:
                        state['level'] = v['level']
                        say('volume %.2f' % v['level'])
                    if 'muted' in v:
                        state['muted'] = v['muted']
                        say('muted', v['muted'])
                    c.sendall(receiver_status(req))
                elif t == 'LOAD':
                    m = p['media']
                    say('load', m['contentType'], m['contentId'])
                    if m['contentId'].startswith('http://127.0.0.1:'):
                        fetch(m['contentId'])
                    c.sendall(pack('t1', NS + 'media', {'type': 'MEDIA_STATUS', 'requestId': req,
                                   'status': [{'mediaSessionId': 1, 'playerState': 'PLAYING'}]}))


if len(sys.argv) > 1 and sys.argv[1] == '--relay':
    relay(sys.argv[-1])
else:
    ls = socket.socket()
    ls.bind(('127.0.0.1', 0))
    ls.listen(8)
    say('port', ls.getsockname()[1])
    while True:
        conn, _ = ls.accept()
        threading.Thread(target=serve, args=(conn,), daemon=True).start()
