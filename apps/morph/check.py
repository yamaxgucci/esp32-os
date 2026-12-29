#!/usr/bin/env python3
"""MORPH in the emulator: see check.ps1, which calls this.

    check.py waves DIR     two WAV files to be loaded: a table and a recording
    check.py shots PORT    walk through the program with the mouse, a picture of every page
    check.py sound         measure build/morph-*.wav
    check.py log FILE      what the program said of itself

Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""
import glob
import json
import math
import os
import re
import socket
import struct
import subprocess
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


def put_wav(path, rate, xs):
    with wave.open(path, "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(rate)
        f.writeframes(struct.pack("<%dh" % len(xs), *[int(max(-1, min(1, x)) * 32000) for x in xs]))


def waves(to):
    t = []
    for k in range(8):                       # eight frames of 2048: a sine that gets more harmonics
        for i in range(2048):
            t.append(0.6 * sum(math.sin(2 * math.pi * h * i / 2048) / h for h in range(1, 2 + 2 * k)))
    put_wav(os.path.join(to, "TABLE.WAV"), 44100, t)
    r, xs = 1, []
    for i in range(11025):                   # half a second of a drum
        r = (r * 1103515245 + 12345) & 0x7FFFFFFF
        xs.append((r / 0x3FFFFFFF - 1) * 0.5 * math.exp(-i / 900) + 0.5 * math.sin(i * 0.05) * math.exp(-i / 2500))
    put_wav(os.path.join(to, "HIT.WAV"), 22050, xs)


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
        p = os.path.join(BUILD, "morph-shot.ppm").replace("\\", "/")
        self.ask("screendump", filename=p)
        d = open(p, "rb").read()
        os.unlink(p)
        m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", d)
        return int(m[1]), int(m[2]), d[m.end():]


    def where(self):
        """Where both cores are, a few times over: for addr2line when nothing moves."""
        for _ in range(6):
            r = []
            for cpu in (0, 1):
                t = self.ask("human-monitor-command", **{"command-line": "info registers", "cpu-index": cpu})["return"]
                r.append(" ".join(re.findall(r"(?:PC|A00|PS|INTSET|EXCCAUSE)=\s*([0-9a-f]+)", t)))
            print("    cores at " + " | ".join(r))
            time.sleep(0.2)
        if os.environ.get("MORPH_GDB"):
            stack = "x/220a ((StaticTask_t *)%s)->pxDummy1"
            say = ["set pagination off", "target remote 127.0.0.1:45571", "thread apply all bt 24"]
            say += ["p *(char(*)[16])((StaticTask_t *)%s)->ucDummy7" % t for t in ("'console.c'::s_task", "s_procs[0].task")]
            say += [stack % "'console.c'::s_task", stack % "s_procs[0].task", "p s_procs[0]"]
            a = [os.environ["MORPH_GDB"], "-batch"]
            for x in say:
                a += ["-ex", x]
            subprocess.run(a + [os.path.join(BUILD, "argonos.elf")], stdout=open(os.path.join(BUILD, "morph-gdb.log"), "w"), stderr=subprocess.STDOUT, timeout=60)


def png(path, w, h, px):
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    rows = b"".join(b"\0" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


class Enough(Exception):
    pass


def shots(port):
    from inputplay import BTN_LEFT, Guest
    q, g, seen, told = Qmp(port), Guest(60), {}, []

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
        time.sleep(wait)
        w, h, px = q.picture()
        png(os.path.join(BUILD, "morph-%s.png" % name), w, h, px)
        some = len(set(px[i:i + 3] for i in range(0, len(px), 3 * 7)))
        note((w, h) == (320, 240) and some > 12 and px not in seen.values(), "%s: %dx%d, %d colours" % (name, w, h, some))
        if px in seen.values() and not told:
            told.append(1)
            q.where()
            if len(sys.argv) > 3:
                sys.exit(1)
        seen[name] = px
        if name == os.environ.get("MORPH_LAST"):
            raise Enough()

    def drag(x0, y0, x1, y1):
        g.move(x0, y0)
        g.press(BTN_LEFT)
        g.glide(x1, y1, 12)
        g.release(BTN_LEFT)
        time.sleep(0.4)

    shot("home", 2)
    g.move(150, 230); g.press(BTN_LEFT)      # a key of the piano, held
    shot("key")
    g.release(BTN_LEFT)
    tap(160, 42, 2); shot("sounds"); tap(145, 63, 4)     # another sound: its tables are made
    tap(280, 190); shot("setup"); tap(282, 36)
    tap(68, 10); shot("osc")
    tap(247, 64); shot("tables"); tap(160, 95, 4)
    drag(20, 125, 60, 100); shot("position")
    tap(255, 95); shot("formula"); tap(214, 95)
    tap(298, 95, 2); shot("wave-files"); tap(80, 59, 5); shot("table-from-file")
    tap(60, 125); shot("warp"); tap(282, 36)
    tap(100, 36); shot("osc-b")
    tap(165, 36); shot("sub-noise"); tap(220, 175, 2); tap(80, 59, 3); shot("recording")
    tap(114, 10); shot("filter")
    tap(159, 10); shot("env")
    tap(205, 10); drag(10, 70, 300, 115); shot("lfo")
    tap(248, 36); tap(114, 10); drag(140, 125, 175, 110); time.sleep(2.6); shot("lfo-to-resonance")
    tap(251, 10); shot("matrix")
    tap(297, 10); tap(70, 137); shot("fx")
    tap(22, 10); tap(38, 190); shot("name")
    for c in "test7":
        key(c)
        time.sleep(0.15)
    key("enter")
    time.sleep(3)
    tap(160, 42, 2); tap(40, 163, 1); shot("my-sounds")
    key("esc")
    time.sleep(1)
    for c in "zcbm":                         # four notes by the keys of a computer
        key(c, True, False)
        time.sleep(0.1)
    shot("chord-by-keys", 0.5)
    for c in "zcbm":
        key(c, False, True)
    time.sleep(6)
    for _ in range(3):                       # one is enough; a lost connection takes a key with it, and the shell minds none
        key("esc")
        time.sleep(3)
    for c in "echo slept well":
        key(c)
        time.sleep(0.06)
    key("enter")
    time.sleep(1)


def sound():
    import array
    fs = sorted(glob.glob(os.path.join(BUILD, "morph-s*.wav")))
    note(len(fs) >= 3, "%d recordings" % len(fs))
    for p in fs:
        with wave.open(p) as f:
            rate, ch, n = f.getframerate(), f.getnchannels(), f.getnframes()
            a = array.array("h", f.readframes(n))
        l = a[::2]
        body, tail = l[:n * 3 // 4], l[n - rate // 20:]
        rms = math.sqrt(sum(x * x for x in body) / len(body)) / 32768
        top = max(abs(x) for x in a) / 32768
        dc = sum(body) / len(body) / 32768
        end = max(abs(x) for x in tail) / 32768
        full = sum(1 for x in a if abs(x) >= 32767)
        # keys are let go half a second before the end: a pad is still going out by then
        note(ch == 2 and rate == 44100 and n > rate * 3.9 and 0.03 < rms < 0.5 and top < 0.99 and abs(dc) < 0.01 and full == 0 and end < top / 2,
             "%s: %d Hz, %.1f s, rms %.1f dB, peak %.1f dB, dc %.4f, the end %.1f dB" % (os.path.basename(p), rate, n / rate, 20 * math.log10(rms + 1e-9), 20 * math.log10(top + 1e-9), dc, 20 * math.log10(end + 1e-9)))


def log(path):
    t = re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", "", open(path, encoding="utf-8", errors="replace").read())
    loud = [int(x) for x in re.findall(r"loudest (\d+)", t)]
    note(max(loud or [0]) > 5, "what was played by hand was heard: loudest %s%%" % max(loud or [0]))
    note(not re.search(r"Guru|panic|fault|abort|not enough memory", t), "nothing fell")
    note(re.search(r"\(pid \d+\)\s+returned 0", t), "it was left by Esc")
    note("shots: ok" in t, "every page was photographed")
    note("the formula is wrong" not in t, "every formula is understood")


what = sys.argv[1]
PARTS = {"waves": lambda: waves(sys.argv[2]), "shots": lambda: shots(int(sys.argv[2])), "sound": sound, "log": lambda: log(sys.argv[2])}
try:
    PARTS[what]()
except Enough:
    pass
except Exception:                            # here, where it is shown whole
    traceback.print_exc(file=sys.stdout)
    BAD.append("it stopped")
print("%s: %s" % (what, "%d FAILED" % len(BAD) if BAD else "ok"))
sys.exit(1 if BAD else 0)
