#!/usr/bin/env python3
"""A stand-in for a XiongMai network camera (DVRIP, TCP): login, keep alive, claim and start of a stream.

    fake_dvrip.py DIR [--password PW]

DIR holds main.h264 and sub.h264 (Annex B, an access unit delimiter in front of every frame, no B frames); they are sent over and over, ten
frames a second, cut into messages anywhere. Prints "port N" when it listens; every login, claim and start is a line on stdout. A file
With a file DIR/live the two streams go by one clock, as a live camera's do: a stream begins where the clock is (at the next key frame), not at the start.
DIR/drop, when it appears, is removed and the stream's connection is closed (a camera that goes away for a moment).
DIR/alarm ("EVENT Start|Stop"), when it appears, is removed and told to whoever asked for alarms. DIR/files.json lists the recordings of the
card; each, fetched, is 30 pictures of the small stream with six seconds of sound, sent slowly while DIR/slow is there. Played ("Start") it is as long as
files.json says, five pictures a second with their sound, from the asked time (which may be in the middle of a group of pictures), sent as fast as it is read.
"""
import calendar
import hashlib
import json
import os
import re
import socket
import struct
import sys
import threading
import time

PARAM = [{"AeSensitivity": 5, "DayNightColor": "0x00000003", "PictureFlip": "0x1", "PictureMirror": "0x00000000", "Odd": {"DayNightColors": ["}", "]"]}}]
LAMP = {"Brightness": 50, "WorkMode": "Close", "WorkPeriod": {"EHour": 6}}

HASHSET = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"


def sofia(pw):
    d = hashlib.md5(pw.encode()).digest()
    return "".join(HASHSET[(d[2 * i] + d[2 * i + 1]) % 62] for i in range(8))


TONE = (b"\xaa" * 8 + b"\x2a" * 8) * 50          # a loud 500 Hz square wave, A-law, a tenth of a second


def say(*a):
    print(*a, flush=True)


def frames(path):
    data = open(path, "rb").read()
    cuts = [m.start() for m in re.finditer(b"\x00\x00\x00\x01\x09", data)]
    out = []
    for a, b in zip(cuts, cuts[1:] + [len(data)]):
        unit = data[a + 6:b]            # without the delimiter, as a camera sends it
        key = any((unit[m.end()] & 0x1f) == 5 for m in re.finditer(b"\x00\x00\x01", unit) if m.end() < len(unit))
        out.append((key, unit))
    return out


def recv_all(s, n):
    b = b""
    while len(b) < n:
        x = s.recv(n - len(b))
        if not x:
            raise OSError("closed")
        b += x
    return b


def recv_msg(s):
    h = struct.unpack("<BBHIIBBHI", recv_all(s, 20))
    return h[7], json.loads(recv_all(s, h[8]).rstrip(b"\x00\n"))


def send_msg(s, msg, body, session=1, lock=None):
    data = struct.pack("<BBHIIBBHI", 0xff, 1, 0, session, 0, 0, 0, msg, len(body)) + body
    if lock:
        with lock:
            s.sendall(data)
    else:
        s.sendall(data)


class Camera:
    def __init__(self, folder, password):
        self.folder, self.password = folder, password
        self.claimed = {}               # (session, stream type) -> the data connection
        self.sessions = 41
        self.began = None               # DIR/live: when the first stream was started
        self.config = {"Camera.Param": PARAM, "Camera.WhiteLight": LAMP, "fVideo.Volume": [{"AudioMode": "Single", "LeftVolume": 78, "RightVolume": 78}],
                       # (the same names deeper inside must be left alone)
                       "Detect.MotionDetect": [{"AlarmType": 0, "Enable": True, "EventHandler": {"Level": 9, "Enable": False}, "Level": 3}],
                       "Detect.HumanDetection": [{"Enable": False, "PedRule": [{"Enable": True}]}],
                       "Detect.DetectTrack": {"Enable": 0, "ReturnTime": 3, "Sensitivity": 2}}

    def stream(self, kind, sock):
        name = "main" if kind == "Main" else "sub"
        units = frames(os.path.join(self.folder, name + ".h264"))
        w, h = (int(v) for v in open(os.path.join(self.folder, name + ".size")).read().split())
        pending = b""
        n = 0
        if os.path.exists(os.path.join(self.folder, "live")):
            if self.began is None:
                self.began = time.time()
            n = int((time.time() - self.began) * 10)
            while not units[n % len(units)][0]:
                n += 1
            time.sleep(max(0.0, n / 10 - (time.time() - self.began)))
        try:
            while True:
                key, unit = units[n % len(units)]
                n += 1
                if key:
                    head = struct.pack("<4sBBBBII", b"\x00\x00\x01\xfc", 2, 10, min(w // 8, 255), min(h // 8, 255), 0, len(unit))
                else:
                    head = struct.pack("<4sI", b"\x00\x00\x01\xfd", len(unit))
                pending += head + unit + struct.pack("<4sBBH", b"\x00\x00\x01\xfa", 14, 2, 800) + TONE
                while len(pending) > 700:                       # messages end anywhere in a frame
                    send_msg(sock, 1412, pending[:700])
                    pending = pending[700:]
                send_msg(sock, 1412, pending)
                pending = b""
                drop = os.path.join(self.folder, "drop")
                if os.path.exists(drop):
                    os.unlink(drop)
                    say("dropped")
                    break
                time.sleep(0.1)
        except OSError:
            say("stream closed")
        try:
            sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def alarms(self, sock, session, lock):
        path = os.path.join(self.folder, "alarm")
        try:
            while True:
                time.sleep(0.05)
                if sock.fileno() < 0:       # (closed: an alarm is for whoever listens now)
                    return
                if os.path.exists(path):
                    event, status = open(path).read().split()
                    os.unlink(path)
                    body = {"Name": "AlarmInfo", "SessionID": session, "AlarmInfo": {"Channel": 0, "Event": event, "Status": status, "StartTime": "2026-01-01 00:00:00"}}
                    send_msg(sock, 1504, json.dumps(body).encode() + b"\n\x00", lock=lock)
                    say("alarm", event, status)
        except OSError:
            pass

    def playback(self, sock):
        units = frames(os.path.join(self.folder, "sub.h264"))
        w, h = (int(v) for v in open(os.path.join(self.folder, "sub.size")).read().split())
        data = b""
        for n in range(30):
            key, unit = units[n % len(units)]
            head = struct.pack("<4sBBBBII", b"\x00\x00\x01\xfc", 2, 10, min(w // 8, 255), min(h // 8, 255), 0, len(unit)) if key else struct.pack("<4sI", b"\x00\x00\x01\xfd", len(unit))
            data += head + unit + struct.pack("<4sBBH", b"\x00\x00\x01\xfa", 14, 2, 1600) + TONE + TONE      # (6 s of sound: not the rate the stream claims)
        try:
            for at in range(0, len(data), 900):
                send_msg(sock, 1426, data[at:at + 900])
                while os.path.exists(os.path.join(self.folder, "slow")):
                    send_msg(sock, 1426, b"\x00")
                    time.sleep(0.2)
            send_msg(sock, 1426, b"")
        except OSError:
            pass

    def replay(self, sock, name, asked):
        units = frames(os.path.join(self.folder, "sub.h264"))
        w, h = (int(v) for v in open(os.path.join(self.folder, "sub.size")).read().split())
        entry = next(f for f in json.load(open(os.path.join(self.folder, "files.json"))) if f["FileName"] == name)
        secs = lambda t: calendar.timegm(time.strptime(t, "%Y-%m-%d %H:%M:%S"))
        begin, end, at = secs(entry["BeginTime"]), secs(entry["EndTime"]), secs(asked)
        if at > begin:
            at += 1 - (at - begin) % 2      # (a key frame every 2 s: an odd second is in the middle)
        pending = b""
        try:
            for n in range((end - begin) * 5):
                key, unit = units[n % len(units)]
                when = begin + n // 5
                if when < at:                       # (like a real camera: from the asked time on, the next key frame or not)
                    continue
                if key:
                    t = time.gmtime(when)
                    stamp = (t.tm_year - 2000) << 26 | t.tm_mon << 22 | t.tm_mday << 17 | t.tm_hour << 12 | t.tm_min << 6 | t.tm_sec
                    head = struct.pack("<4sBBBBII", b"\x00\x00\x01\xfc", 2, 10, w // 8, h // 8, stamp, len(unit))
                else:
                    head = struct.pack("<4sI", b"\x00\x00\x01\xfd", len(unit))
                pending += head + unit + struct.pack("<4sBBH", b"\x00\x00\x01\xfa", 14, 2, 1600) + TONE + TONE
                while len(pending) > 900:
                    send_msg(sock, 1422, pending[:900])
                    pending = pending[900:]
            send_msg(sock, 1422, pending)
            send_msg(sock, 1422, b"")
            say("replayed to the end")
        except OSError:
            pass

    def sound(self, s):
        """The sound the client sends to the loudspeaker: messages 1432 with a header 00 00 01 FA 0E and the A-law samples."""
        pieces = samples = 0
        try:
            while True:
                h = struct.unpack("<BBHIIBBHI", recv_all(s, 20))
                body = recv_all(s, h[8])
                if h[7] == 1432 and body[:5] == b"\x00\x00\x01\xfa\x0e" and struct.unpack("<H", body[6:8])[0] == len(body) - 8:
                    pieces += 1
                    samples += len(body) - 8
                else:
                    say("bad sound message", h[7], body[:8].hex())
        except OSError:
            pass
        say("talk sound", pieces, samples)

    def client(self, s):
        lock = threading.Lock()
        try:
            while True:
                msg, body = recv_msg(s)
                if msg == 1000:
                    good = body.get("UserName") == "admin" and body.get("PassWord") == sofia(self.password)
                    say("login", body.get("UserName"), "ok" if good else "refused")
                    self.sessions += 1
                    answer = {"Ret": 100, "SessionID": "0x%08X" % self.sessions, "AliveInterval": 4, "ChannelNum": 1} if good else {"Ret": 203}
                    send_msg(s, 1001, json.dumps(answer).encode() + b"\n\x00")
                elif msg == 1413:
                    kind = body["OPMonitor"]["Parameter"]["StreamType"]
                    say("claim", kind)
                    self.claimed[body["SessionID"], kind] = s      # (before the answer: the start may follow at once)
                    send_msg(s, 1414, b'{"Ret":100}\n\x00')
                    while s.recv(4096):                          # the data connection only listens from here
                        pass
                    return
                elif msg == 1410:
                    kind = body["OPMonitor"]["Parameter"]["StreamType"]
                    say("start", kind)
                    send_msg(s, 1411, b'{"Ret":100}\n\x00')
                    who = body["SessionID"], kind
                    if who in self.claimed:
                        threading.Thread(target=self.stream, args=(kind, self.claimed.pop(who)), daemon=True).start()
                elif msg == 1400:
                    p = body["OPPTZControl"]
                    say("ptz", p["Command"], p["Parameter"]["Preset"], p["Parameter"]["Step"])
                    send_msg(s, 1401, b'{"Ret":100}\n\x00')
                elif msg == 1042:
                    name = body["Name"]
                    answer = {"Name": name, "Ret": 100, name: self.config[name]} if name in self.config else {"Name": name, "Ret": 607}
                    send_msg(s, 1043, json.dumps(answer).encode() + b"\n\x00")
                elif msg == 1040:
                    name = body["Name"]
                    self.config[name] = body[name]
                    say("set", name, json.dumps(body[name], sort_keys=True))
                    send_msg(s, 1041, b'{"Ret":100}\n\x00')
                elif msg == 1500:
                    say("subscribe")
                    send_msg(s, 1501, b'{"Ret":100}\n\x00', lock=lock)
                    threading.Thread(target=self.alarms, args=(s, body["SessionID"], lock), daemon=True).start()
                elif msg == 1440:
                    q = body["OPFileQuery"]
                    say("files", q["BeginTime"].replace(" ", "_"), q["EndTime"].replace(" ", "_"))
                    path = os.path.join(self.folder, "files.json")
                    found = [f for f in (json.load(open(path)) if os.path.exists(path) else []) if q["BeginTime"] <= f["BeginTime"] <= q["EndTime"]]
                    answer = {"Ret": 100, "OPFileQuery": found[:64]} if found else {"Ret": 119}
                    send_msg(s, 1441, json.dumps(answer).encode() + b"\n\x00")
                elif msg == 1424:
                    name = body["OPPlayBack"]["Parameter"]["FileName"]
                    say("claim play", name)
                    self.claimed[body["SessionID"], "play"] = s
                    send_msg(s, 1425, b'{"Ret":100}\n\x00')
                    while s.recv(4096):
                        pass
                    return
                elif msg == 1420:
                    action = body["OPPlayBack"]["Action"]
                    if action == "Start":
                        say("playback", action, body["OPPlayBack"]["StartTime"].split()[1])
                    else:
                        say("playback", action)
                    send_msg(s, 1421, b'{"Ret":100}\n\x00')
                    who = body["SessionID"], "play"
                    if action == "DownloadStart" and who in self.claimed:
                        threading.Thread(target=self.playback, args=(self.claimed.pop(who),), daemon=True).start()
                    elif action == "Start" and who in self.claimed:
                        args = (self.claimed.pop(who), body["OPPlayBack"]["Parameter"]["FileName"], body["OPPlayBack"]["StartTime"])
                        threading.Thread(target=self.replay, args=args, daemon=True).start()
                elif msg == 1020:
                    name = body["Name"]
                    what = {"SystemInfo": {"DeviceModel": "FAKE-CAM"},
                            "StorageInfo": [{"Partition": [{"TotalSpace": "0x0000EA00"}, {"TotalSpace": "0x00000400"}]}]}[name]
                    send_msg(s, 1021, json.dumps({"Name": name, "Ret": 100, name: what}).encode() + b"\n\x00")
                elif msg == 1452:
                    send_msg(s, 1453, b'{"Name":"OPTimeQuery","OPTimeQuery":"2001-02-03 04:05:06","Ret":100}\n\x00')
                elif msg == 1450:
                    name = body["Name"]
                    say("order", name, json.dumps(body[name], sort_keys=True))
                    send_msg(s, 1451, b'{"Ret":100}\n\x00')
                elif msg == 1434:
                    say("claim talk", body["OPTalk"]["AudioFormat"]["EncodeType"])
                    send_msg(s, 1435, b'{"Ret":100}\n\x00')
                    self.sound(s)
                    return
                elif msg == 1430:
                    say("talk", body["OPTalk"]["Action"])
                    send_msg(s, 1431, b'{"AudioFormat":{"EncodeType":"G711_ALAW","SampleBit":16,"SampleRate":8000},"Name":"OPTalk","Ret":100}\n\x00', lock=lock)
                elif msg == 1006:
                    say("keepalive")
                    send_msg(s, 1007, b'{"Ret":100}\n\x00', lock=lock)
        except (OSError, ValueError):
            pass
        finally:
            s.close()


def main():
    folder = sys.argv[1]
    password = sys.argv[sys.argv.index("--password") + 1] if "--password" in sys.argv else ""
    cam = Camera(folder, password)
    l = socket.socket()
    l.bind(("127.0.0.1", 0))
    l.listen(8)
    say("port", l.getsockname()[1])
    while True:
        s, _ = l.accept()
        threading.Thread(target=cam.client, args=(s,), daemon=True).start()


if __name__ == "__main__":
    main()
