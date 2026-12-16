#!/usr/bin/env python3
"""A person's hands on an X11 desktop, driven over SSH: no root, nothing installed.

  desk.py shot [scale]            PNG of the screen to stdout (scale 0.1..1)
  desk.py shot-crop x0 y0 x1 y1   PNG of a region, full size
  desk.py pos                     where the pointer is
  desk.py move X Y                glide there along a curve, as a hand does
  desk.py click X Y [button]      glide, then press and release (1 left, 3 right)
  desk.py dbl X Y                 glide, then a double click
  desk.py type TEXT               type it, a key at a time, latin layout
  desk.py key COMBO [COMBO..]     e.g. ctrl+shift+r  Return  F10  alt+F4  Escape
  desk.py scroll X Y N            wheel N notches (+ down, - up) at X Y
  desk.py wait S                  sleep S seconds (to chain several in one call)

Several commands in one call: separate them with `--`.
Screens come from PIL (XGetImage); input from libXtst (XTEST), as a real device.
"""
import ctypes, ctypes.util, io, math, os, random, sys, time

os.environ.setdefault("DISPLAY", ":0")
X = ctypes.cdll.LoadLibrary("libX11.so.6")
XT = ctypes.cdll.LoadLibrary("libXtst.so.6")
X.XOpenDisplay.restype = ctypes.c_void_p
X.XDefaultRootWindow.restype = ctypes.c_ulong
X.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
X.XStringToKeysym.restype = ctypes.c_ulong
X.XStringToKeysym.argtypes = [ctypes.c_char_p]
X.XKeysymToKeycode.restype = ctypes.c_ubyte
X.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
X.XkbKeycodeToKeysym.restype = ctypes.c_ulong
X.XkbKeycodeToKeysym.argtypes = [ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_int, ctypes.c_int]
X.XFlush.argtypes = [ctypes.c_void_p]
X.XQueryPointer.argtypes = [ctypes.c_void_p, ctypes.c_ulong] + [ctypes.c_void_p] * 7
X.XkbLockGroup.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint]
XT.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
XT.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
XT.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]

D = X.XOpenDisplay(os.environ["DISPLAY"].encode())
if not D:
    sys.exit("no display " + os.environ["DISPLAY"])
ROOT = X.XDefaultRootWindow(D)


def pos():
    r, c = ctypes.c_ulong(), ctypes.c_ulong()
    rx, ry, wx, wy = (ctypes.c_int() for _ in range(4))
    m = ctypes.c_uint()
    X.XQueryPointer(D, ROOT, ctypes.byref(r), ctypes.byref(c), ctypes.byref(rx),
                    ctypes.byref(ry), ctypes.byref(wx), ctypes.byref(wy), ctypes.byref(m))
    return rx.value, ry.value


def warp(x, y):
    XT.XTestFakeMotionEvent(D, -1, int(round(x)), int(round(y)), 0)
    X.XFlush(D)


def move(x, y):
    """A curve with one random bend, fast in the middle and slow at both ends,
    a few pixels of tremble, and a small overshoot settled back on long moves."""
    x0, y0 = pos()
    dist = math.hypot(x - x0, y - y0)
    if dist < 2:
        warp(x, y)
        return
    ms = min(900, 180 + dist * 0.9) * random.uniform(0.85, 1.15)
    steps = max(8, int(ms / 9))
    bend = random.uniform(-0.25, 0.25) * dist
    nx, ny = -(y - y0) / dist, (x - x0) / dist
    cx, cy = (x0 + x) / 2 + nx * bend, (y0 + y) / 2 + ny * bend
    over = dist > 250 and random.random() < 0.6
    tx, ty = (x + (x - x0) / dist * random.uniform(4, 10), y + (y - y0) / dist * random.uniform(4, 10)) if over else (x, y)
    for i in range(1, steps + 1):
        t = i / steps
        e = t * t * (3 - 2 * t)
        bx = (1 - e) ** 2 * x0 + 2 * (1 - e) * e * cx + e * e * tx
        by = (1 - e) ** 2 * y0 + 2 * (1 - e) * e * cy + e * e * ty
        j = 0.0 if i == steps else random.uniform(-0.6, 0.6)
        warp(bx + j, by + j)
        time.sleep(ms / steps / 1000)
    if over:
        time.sleep(random.uniform(0.04, 0.09))
        for i in range(1, 6):
            warp(tx + (x - tx) * i / 5, ty + (y - ty) * i / 5)
            time.sleep(0.012)
    warp(x, y)


def button(b, down):
    XT.XTestFakeButtonEvent(D, b, 1 if down else 0, 0)
    X.XFlush(D)


def click(x, y, b=1, n=1):
    move(x, y)
    time.sleep(random.uniform(0.06, 0.16))
    for k in range(n):
        button(b, True)
        time.sleep(random.uniform(0.05, 0.11))
        button(b, False)
        if k + 1 < n:
            time.sleep(random.uniform(0.07, 0.12))


ALIAS = {"ctrl": "Control_L", "control": "Control_L", "shift": "Shift_L", "alt": "Alt_L",
         "super": "Super_L", "win": "Super_L", "enter": "Return", "esc": "Escape",
         "del": "Delete", "pgup": "Prior", "pgdn": "Next", "space": "space", "tab": "Tab",
         "backspace": "BackSpace", "up": "Up", "down": "Down", "left": "Left", "right": "Right"}
NAMES = {" ": "space", "!": "exclam", '"': "quotedbl", "#": "numbersign", "$": "dollar",
         "%": "percent", "&": "ampersand", "'": "apostrophe", "(": "parenleft", ")": "parenright",
         "*": "asterisk", "+": "plus", ",": "comma", "-": "minus", ".": "period", "/": "slash",
         ":": "colon", ";": "semicolon", "<": "less", "=": "equal", ">": "greater", "?": "question",
         "@": "at", "[": "bracketleft", "\\": "backslash", "]": "bracketright", "^": "asciicircum",
         "_": "underscore", "`": "grave", "{": "braceleft", "|": "bar", "}": "braceright",
         "~": "asciitilde", "\n": "Return", "\t": "Tab"}


def code_of(name):
    ks = X.XStringToKeysym(ALIAS.get(name.lower(), name).encode())
    if not ks:
        sys.exit("no such key: " + name)
    kc = X.XKeysymToKeycode(D, ks)
    if not kc:
        sys.exit("no keycode for: " + name)
    return ks, kc


def press(kc, down):
    XT.XTestFakeKeyEvent(D, kc, 1 if down else 0, 0)
    X.XFlush(D)


def latin():
    X.XkbLockGroup(D, 0x100, 0)   # the first layout (us): what `type` spells in
    X.XFlush(D)
    time.sleep(0.05)


def key(combo):
    latin()
    codes = [code_of(p)[1] for p in combo.split("+")]
    for kc in codes:
        press(kc, True)
        time.sleep(random.uniform(0.02, 0.05))
    time.sleep(random.uniform(0.04, 0.09))
    for kc in reversed(codes):
        press(kc, False)
        time.sleep(random.uniform(0.01, 0.03))


def type_text(text):
    latin()
    shift = code_of("Shift_L")[1]
    for ch in text:
        ks, kc = code_of(NAMES.get(ch, ch))
        need_shift = X.XkbKeycodeToKeysym(D, kc, 0, 0) != ks
        if need_shift:
            press(shift, True)
            time.sleep(0.02)
        press(kc, True)
        time.sleep(random.uniform(0.03, 0.07))
        press(kc, False)
        if need_shift:
            press(shift, False)
        time.sleep(random.uniform(0.04, 0.13))


def shot(scale=1.0, box=None):
    from PIL import ImageGrab
    im = ImageGrab.grab(xdisplay=os.environ["DISPLAY"])
    if box:
        im = im.crop(box)
    if scale != 1.0:
        im = im.resize((int(im.width * scale), int(im.height * scale)))
    out = io.BytesIO()
    im.save(out, "PNG")
    sys.stdout.buffer.write(out.getvalue())
    sys.stdout.flush()


def run(args):
    cmd, a = args[0], args[1:]
    if cmd == "shot":
        shot(float(a[0]) if a else 1.0)
    elif cmd == "shot-crop":
        shot(1.0, tuple(int(v) for v in a[:4]))
    elif cmd == "pos":
        print("%d %d" % pos())
    elif cmd == "move":
        move(int(a[0]), int(a[1]))
    elif cmd == "click":
        click(int(a[0]), int(a[1]), int(a[2]) if len(a) > 2 else 1)
    elif cmd == "dbl":
        click(int(a[0]), int(a[1]), 1, 2)
    elif cmd == "type":
        type_text(" ".join(a))
    elif cmd == "key":
        for c in a:
            key(c)
            time.sleep(random.uniform(0.08, 0.2))
    elif cmd == "scroll":
        move(int(a[0]), int(a[1]))
        n = int(a[2])
        for _ in range(abs(n)):
            b = 5 if n > 0 else 4
            button(b, True); button(b, False)
            time.sleep(random.uniform(0.05, 0.12))
    elif cmd == "wait":
        time.sleep(float(a[0]))
    else:
        sys.exit("unknown command: " + cmd)


if __name__ == "__main__":
    argv, cur = sys.argv[1:], []
    for w in argv + ["--"]:
        if w == "--":
            if cur:
                run(cur)
            cur = []
        else:
            cur.append(w)
