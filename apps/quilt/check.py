#!/usr/bin/env python3
"""QUILT in the emulator: see check.ps1, which calls this.

    check.py shots PORT           walk through the program with the mouse, a picture of every page
    check.py PART LOG DIR OTHER   what the console and the card say of a part that has run

Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""
import array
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
    print(("  ok   " if ok else "  FAIL ") + text, flush=True)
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
            if "error" in r:
                raise SystemExit("qmp: %s: %s" % (what, r["error"]))
            if "return" in r:
                return r

    def picture(self):
        p = os.path.join(BUILD, "quilt-shot.ppm").replace("\\", "/")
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

    def tap(x, y, wait=0.6):
        g.move(x, y)
        time.sleep(0.15)
        g.button(BTN_LEFT)
        time.sleep(wait)

    def shot(name, wait=0.8, known=False):
        time.sleep(wait)
        w, h, px = q.picture()
        png(os.path.join(BUILD, "quilt-%s.png" % name), w, h, px)
        some = len(set(px[i:i + 3] for i in range(0, len(px), 3 * 7)))
        note((w, h) == (320, 240) and some > 12 and (known or px not in seen.values()), "%s: %dx%d, %d colours" % (name, w, h, some))
        seen[name] = px

    def drag(x0, y0, x1, y1):
        g.move(x0, y0)
        g.press(BTN_LEFT)
        g.glide(x1, y1, 12)
        g.release(BTN_LEFT)
        time.sleep(0.4)

    def page(n):
        tap(32 + 64 * n, 227)

    shot("scenes", 2)
    tap(20, 99); tap(14, 12)                 # the second scene of the example
    shot("playing", 2)
    tap(55, 99); tap(123, 197)               # a clip of drums, and into it
    shot("drums")
    tap(17, 40); tap(61, 131); shot("hit-added")
    page(0); tap(146, 99); tap(123, 197); shot("notes")
    tap(53, 40); shot("loud"); tap(98, 40); shot("knob-lane")
    tap(302, 40); shot("clip-menu"); tap(300, 40)
    page(2); shot("sound-1")
    tap(195, 40); shot("filter"); drag(120, 78, 90, 78); shot("filter-turned"); tap(296, 40); shot("effect")
    page(3); shot("mixer"); drag(95, 110, 95, 150); shot("mixer-moved")
    tap(95, 40); shot("pan"); tap(287, 40); shot("whole")
    tap(14, 12)                              # stop
    page(4); shot("file")
    tap(277, 72); shot("examples"); tap(300, 40)
    tap(199, 72); shot("new"); tap(235, 72, 1.5)    # a new song: yes, drop this one
    page(0); shot("empty")
    tap(55, 66); tap(160, 197, 1.0); shot("new-clip")
    page(1); tap(17, 40)
    for x, y in ((60, 131), (124, 117), (188, 145)):
        tap(x, y, 0.4)
    drag(252, 131, 300, 131)
    shot("drawn")
    page(4); tap(160, 40); shot("name")
    for _ in range(12):
        key("backspace")
        time.sleep(0.06)
    for c in "test7":
        key(c)
        time.sleep(0.15)
    key("enter")
    time.sleep(1)
    shot("named")
    tap(39, 72, 2); shot("saved")
    tap(39, 104, 2)                          # and as a .MID
    page(2)
    for c in "zcbm":                         # four notes by the keys of a computer
        key(c, True, False)
        time.sleep(0.1)
    shot("chord-by-keys", 0.5)
    for c in "zcbm":
        key(c, False, True)
    time.sleep(5.5)                          # what is said of itself comes every five seconds
    page(4); tap(118, 72, 1.5); shot("open"); tap(80, 75, 2); shot("opened")
    for _ in range(3):                       # one is enough; a lost connection takes a key with it, and the shell minds none
        key("esc")
        time.sleep(2)
        shot("leaving", 0, True)
        tap(80, 75, 2)
    for c in "echo slept well":
        key(c)
        time.sleep(0.06)
    key("enter")
    time.sleep(1)


def text(path):
    """Without the spaces: the console is a screen that is repainted, lines are cut anywhere."""
    return re.sub(r"\x1b\[[0-9;?]*[A-Za-z]|\s", "", open(path, encoding="latin-1").read())


def seek(what, t):
    return re.search(what.replace(" ", ""), t, re.S)


LINE = r"quilt: gave (\d+)%.*?gaps (\d+), card late (\d+); load (\d+)%, worst turn (\d+)%, (\d+) ms late.*?card read (\d+) us, voices (\d+) of (\d+), not had (\d+), loudest (\d+)%, scene (\d+), midi (\d+), late (\d+) us"


def said(t):
    r = [[int(x) for x in m] for m in re.findall(LINE.replace(" ", ""), t, re.S)]
    for x in r:
        print("       gave %d%%, gaps %d, card late %d; load %d%%, worst %d%%, %d ms late, card %d us, voices %d of %d, not had %d, loudest %d%%, scene %d, midi %d late %d us" % tuple(x))
    return r


def fell(t):
    note(not seek(r"Guru|panic|fault|abort|not enough memory|out of memory", t), "nothing fell")
    note(not seek(r"did not start|already has \d+ threads|no audio tracks", t), "every thread was given")


def files(t, where, other):
    fell(t)
    note(t.count(",thesame") >= 3 and "checkok" in t, "every example is written and read back the same")
    note("quilt:namesok" in t, "a song goes over its own file and over no other")
    m = seek(r"mix\.wav, (\d+) s, (\d+)% of real time on one core, (\d+) frames missing", t)
    note(bool(m) and int(m[3]) == 0, "the mix: " + (m[0] if m else "none"))
    with wave.open(os.path.join(where, "mix.wav")) as f:
        rate, ch, n = f.getframerate(), f.getnchannels(), f.getnframes()
        a = array.array("h", f.readframes(n))
    rms = math.sqrt(sum(x * x for x in a) / len(a)) / 32768
    top = max(abs(x) for x in a) / 32768
    end = max(abs(x) for x in a[-rate // 10:]) / 32768
    note(ch == 2 and rate == 22050 and 0.02 < rms < 0.4 and 0.1 < top < 0.99 and end < top / 4, "mix.wav: %.1f s, rms %.1f dB, peak %.1f dB, the end %.1f dB" % (n / rate, 20 * math.log10(rms), 20 * math.log10(top), 20 * math.log10(end + 1e-9)))


def play(t, where, other):
    fell(t)
    r = said(t)
    note(len(r) >= 7, "%d reports" % len(r))
    if not r:
        return
    note(max(x[10] for x in r) > 5, "it is heard")
    note(max(x[6] for x in r) > 0, "the card is read for the audio track: %d us at most" % max(x[6] for x in r))
    note(r[-1][1] == 0 and r[-1][2] == 0, "gaps %d, card late %d" % (r[-1][1], r[-1][2]))
    note(min(x[0] for x in r[1:]) >= 98, "sound for %d%% of the time at least" % min(x[0] for x in r[1:]))


def midi(t, where, other):
    fell(t)
    r = said(t)
    if other == "morph":
        note(bool(r) and r[-1][12] > 0, "events given to the other: %d" % (r[-1][12] if r else 0))
        loud = [int(x) for x in re.findall(r"morph:gave.*?loudest(\d+)", t, re.S)]
        note(max(loud or [0]) > 5, "MORPH sounded by the track: loudest %s%%" % loud)
    else:
        note(t.count("noteon") > 3, "%d notes heard by the system's listener" % t.count("noteon"))


def pages(t, where, other):
    fell(t)
    said(t)
    note("shots:ok" in t, "every page was photographed")
    note(bool(seek(r"QUILT \(pid \d+\) returned 0", t)), "it was left by Esc")
    for n in ("TEST7.QLT", "_LAST.QLT"):
        m = seek(re.escape(n) + r": (\S*?), (\d+) scenes, (\d+) tracks, (\d+) notes, (\d+) bytes, read 1, the same bytes", t.replace("a:\\quilt\\", "").replace(n.lower(), n))
        note(bool(m) and int(m[4]) == 4, "%s: %s" % (n, m[0] if m else "not read back"))
    p = os.path.join(where, "TEST7.MID")
    note(os.path.exists(p) and open(p, "rb").read(4) == b"MThd", "TEST7.MID is a MIDI file")


what = sys.argv[1]
try:
    if what == "shots" and len(sys.argv) == 3:
        shots(int(sys.argv[2]))
    else:
        {"files": files, "play": play, "midi": midi, "shots": pages}[what](text(sys.argv[2]), sys.argv[3], sys.argv[4])
except Exception:                            # here, where it is shown whole
    traceback.print_exc(file=sys.stdout)
    BAD.append("it stopped")
print("%s: %s" % (what, "%d FAILED" % len(BAD) if BAD else "ok"))
sys.exit(1 if BAD else 0)
