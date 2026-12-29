#!/usr/bin/env python3
"""PIANO in the emulator: see check.ps1, which calls this.

    check.py shots PORT    play it with the mouse and the keys, with pictures
    check.py sound         what the board worked out against what this computer did
    check.py log FILE      what the program said of itself
    check.py cyd FILE      the same of two runs on an emulated ESP32

Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""
import json
import math
import os
import re
import socket
import struct
import sys
import time
import traceback
import wave
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
BUILD = os.path.join(ROOT, "build")
BAD = []


def note(ok, text):
    print(("  ok   " if ok else "  FAIL ") + text)
    if not ok:
        BAD.append(text)


class Qmp:
    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), 10)
        self.f = self.s.makefile("rw", encoding="utf-8", newline="\n")
        self.f.readline()
        self.ask("qmp_capabilities")

    def ask(self, what, **a):
        self.f.write(json.dumps({"execute": what, "arguments": a}) + "\n")
        self.f.flush()
        while True:
            r = json.loads(self.f.readline())
            if "return" in r or "error" in r:
                if "error" in r:
                    raise SystemExit("qmp: %s: %s" % (what, r["error"]))
                return r

    def picture(self):
        p = os.path.join(BUILD, "piano-shot.ppm").replace("\\", "/")
        self.ask("screendump", filename=p)
        d = open(p, "rb").read()
        os.unlink(p)
        m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", d)
        return int(m[1]), int(m[2]), d[m.end():]


def png(path, w, h, px):
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    rows = b"".join(b"\0" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def shots(port):
    from inputplay import BTN_LEFT, Guest
    q, g, seen = Qmp(port), Guest(60), {}

    def key(name, down=True, up=True):
        """On a computer that is busy the guest loses the connection now and then: it is made again."""
        try:
            g.send_key(name, down, up)
        except ConnectionError:
            g.kbd = None
            g.send_key(name, down, up)

    def tap(x, y, wait=0.7):
        g.move(x, y)
        time.sleep(0.15)
        g.button(BTN_LEFT)
        time.sleep(wait)

    def shot(name, wait=0.8):
        """What is new and stands still: a computer that is busy paints for seconds."""
        time.sleep(wait)
        w, h, px = q.picture()
        for _ in range(16):
            was = px
            time.sleep(0.6)
            w, h, px = q.picture()
            if px == was and px not in seen.values():
                break
        png(os.path.join(BUILD, "piano-%s.png" % name), w, h, px)
        some = len(set(px[i:i + 3] for i in range(0, len(px), 3 * 7)))
        note((w, h) == (320, 240) and some > 12 and px not in seen.values(), "%s: %dx%d, %d colours" % (name, w, h, some))
        seen[name] = px

    def drag(x0, y0, x1, y1):
        g.move(x0, y0)
        g.press(BTN_LEFT)
        g.glide(x1, y1, 12)
        g.release(BTN_LEFT)
        time.sleep(0.4)

    shot("home", 2)
    g.move(150, 230); g.press(BTN_LEFT)      # a key, held
    shot("key")
    g.release(BTN_LEFT)
    tap(30, 86); shot("pedal", 0.4)          # the pedal down, and strings that go on ringing
    for c in "zcbmq":                        # five notes by the keys of a computer
        key(c, True, False)
        time.sleep(0.1)
        key(c, False, True)
    shot("chord", 0.4)
    tap(30, 86)
    drag(96, 40, 130, 20); shot("touch")
    drag(160, 40, 185, 20); shot("tone")
    tap(270, 112); shot("high")
    tap(74, 86); tap(74, 86); shot("lower")
    tap(150, 86); shot("bright")          # the other piano, and the pad's knobs
    key("f1"); time.sleep(3)               # and back, and again, with no knob touched in between: see log()
    key("f1"); time.sleep(3)
    tap(90, 10); shot("pad")
    drag(40, 40, 80, 20)
    tap(20, 10)
    tap(210, 86); shot("demo", 6)
    tap(210, 86)
    tap(254, 86); shot("ru")
    tap(254, 86)
    for _ in range(3):                       # one is enough; a lost connection takes a key with it, and the shell minds none
        key("esc")
        time.sleep(3)
    for c in "echo slept well":
        key(c)
        time.sleep(0.06)
    key("enter")
    time.sleep(1)


def read(p):
    import array
    with wave.open(p) as f:
        return f.getframerate(), f.getnchannels(), array.array("h", f.readframes(f.getnframes()))


def sound():
    rate, ch, a = read(os.path.join(BUILD, "piano-s.wav"))
    _, _, h = read(os.path.join(BUILD, "piano-host.wav"))
    note(rate == 44100 and ch == 2 and len(a) == len(h), "%d Hz, %d sides, %.1f s, as long as here" % (rate, ch, len(a) / ch / rate))
    n = min(len(a), len(h))
    e = sum((a[i] - h[i]) ** 2 for i in range(n))
    s = sum(h[i] ** 2 for i in range(n))
    top, far = max(abs(x) for x in a), max(abs(a[i] - h[i]) for i in range(n))
    note(s > 0 and e < s * 1e-6, "the difference is %.0f dB under the sound, at most %d steps of 32768" % (-10 * math.log10((e + 1e-9) / (s + 1e-9)), far))
    note(2000 < top < 32700, "peak %.1f dB" % (20 * math.log10(top / 32768)))


def said(path):
    return re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", "", open(path, encoding="utf-8", errors="replace").read())


def log(path):
    t = said(path)
    loud = [int(x) for x in re.findall(r"loudest (\d+)", t)]
    note(max(loud or [0]) > 3, "what was played by hand was heard: loudest %s%%" % max(loud or [0]))
    note(not re.search(r"Guru|panic|fault|abort|not enough memory|damaged", t), "nothing fell")
    note(re.search(r"\(pid \d+\)\s+returned 0", t), "it was left by Esc")
    turns = [b for a, b in sorted(set((int(a), int(b)) for a, b in re.findall(r"change (\d+), now piano (\d)", t)))]  # numbered: a console shows its lines again when it is drawn anew
    note(turns == [1, 0, 1], "the button and F1 change the piano that sounds: %s" % turns)
    note("shots: ok" in t, "every picture was made")


def cyd(path):
    t = re.sub(r"\s+", "", said(path))
    note(not re.search(r"GuruMeditation|abort\(\)|notenoughmemory|outofmemory|damaged|faulted", t), "nothing fell")
    note(len(re.findall(r"PIANO\(pid\d+\)returned0", t)) >= 2, "both runs came to their end")
    heard = [(int(a), int(b)) for a, b in re.findall(r"gave(\d+)%ofthetime.*?tones(\d+),", t)]
    note(sum(1 for a, b in heard if a >= 10 and b >= 5) >= 2, "it played: %s" % heard)


what = sys.argv[1]
PARTS = {"shots": lambda: shots(int(sys.argv[2])), "sound": sound, "log": lambda: log(sys.argv[2]), "cyd": lambda: cyd(sys.argv[2])}
try:
    PARTS[what]()
except Exception:                            # here, where it is shown whole
    traceback.print_exc(file=sys.stdout)
    BAD.append("it stopped")
print("%s: %s" % (what, "%d FAILED" % len(BAD) if BAD else "ok"))
sys.exit(1 if BAD else 0)
