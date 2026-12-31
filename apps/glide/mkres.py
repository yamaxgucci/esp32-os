#!/usr/bin/env python3
"""The letters and the icons of GLIDE, as 4-bit pictures.

    python apps/glide/mkres.py      writes apps/glide/res.c

Letters: PT Sans (OFL), the files of apps/browser/font.  Icons: drawn here,
from lines and circles on a 24x24 field, at two sizes.
"""
import math
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
FONTS = os.path.join(HERE, "..", "browser", "font")
BOLD, REG = "PT_Sans-Web-Bold.ttf", "PT_Sans-Web-Regular.ttf"
out = ["/* Made by mkres.py; do not edit.  Letters: PT Sans, SIL Open Font License 1.1", 
       " * (apps/browser/font/OFL.txt). */", '#include "res.h"', ""]


def pack(im):
    w, h = im.size
    d = list(im.getdata())
    o = bytearray()
    for y in range(h):
        row = [min(15, (v + 8) // 17) for v in d[y * w:(y + 1) * w]] + [0]
        o += bytes(row[x] << 4 | row[x + 1] for x in range(0, w, 2))
    return o


def dump(name, b):
    out.append("static MO_FAR const uint8_t %s[%d] = {" % (name, max(1, len(b))))
    for i in range(0, len(b), 24):
        out.append("    " + ",".join(str(v) for v in b[i:i + 24]) + ",")
    out.append("};")


def font(name, file, size, first, last, only=None, tabular=None):
    f = ImageFont.truetype(os.path.join(FONTS, file), size)
    asc = desc = 0
    bits, gl = bytearray(), []
    for c in range(ord(first), ord(last) + 1):
        ch = chr(c)
        if only and ch not in only:
            gl.append((0, 0, 0, 0, 0, 0))
            continue
        x0, y0, x1, y1 = f.getbbox(ch, anchor="ls")
        adv = round(f.getlength(ch))
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        at = len(bits)
        if w and h:
            im = Image.new("L", (w, h))
            ImageDraw.Draw(im).text((-x0, -y0), ch, 255, font=f, anchor="ls")
            bits += pack(im)
            asc, desc = max(asc, -y0), max(desc, y1)
        if tabular and ch in "0123456789":
            x0 += (tabular - adv) // 2
            adv = tabular
        gl.append((x0, y0, w, h, adv, at))
    dump(name + "_bits", bits)
    out.append("static MO_FAR const mo_glyph_t %s_g[] = {" % name)
    for g in gl:
        out.append("    {%d, %d, %d, %d, %d, %d}," % g)
    out.append("};")
    out.append("mo_font_t %s = {%d, %d, %d, %d, %s_g, %s_bits};\n" % (name, ord(first), ord(last), asc, desc, name, name))
    return len(bits)


# ---- icons: d is a drawing helper in units of a 24x24 field ----
class Pen:
    def __init__(self, size):
        self.k = size * 8 / 24
        self.im = Image.new("L", (size * 8, size * 8))
        self.d = ImageDraw.Draw(self.im)
        self.size = size

    def s(self, *v):
        return [x * self.k for x in v]

    def box(self, x0, y0, x1, y1, r=0, c=255):
        self.d.rounded_rectangle(self.s(x0, y0, x1, y1), r * self.k, fill=c)

    def dot(self, x, y, r, c=255):
        self.d.ellipse(self.s(x - r, y - r, x + r, y + r), fill=c)

    def line(self, pts, w=2, c=255):
        p = [tuple(self.s(*q)) for q in pts]
        self.d.line(p, fill=c, width=round(w * self.k))
        for x, y in pts:
            self.dot(x, y, w / 2, c)

    def poly(self, pts, c=255):
        self.d.polygon([tuple(self.s(*q)) for q in pts], fill=c)

    def done(self):
        return self.im.resize((self.size, self.size), Image.BOX)


def apps(p):
    for x in (3, 13.5):
        for y in (3, 13.5):
            p.box(x, y, x + 7.5, y + 7.5, 2.2)


def gear(p):
    for i in range(8):
        a = i * math.pi / 4
        c, s = math.cos(a), math.sin(a)
        q = [(6, -2.4), (10.4, -1.7), (10.4, 1.7), (6, 2.4)]
        p.poly([(12 + x * c - y * s, 12 + x * s + y * c) for x, y in q])
    p.dot(12, 12, 7.6)
    p.dot(12, 12, 3.3, 0)


def chip(p):
    for i in (7.5, 12, 16.5):
        for a in ((i, 2.5, i, 21.5), (2.5, i, 21.5, i)):
            p.line([a[:2], a[2:]], 1.8)
    p.box(5, 5, 19, 19, 2.6)
    p.box(8.6, 8.6, 15.4, 15.4, 1.2, 0)


def note(p):
    p.dot(7.2, 17.6, 3.4)
    p.dot(17.2, 15.4, 3.4)
    p.poly([(8.6, 5.6), (20.6, 2.8), (20.6, 7.2), (8.6, 10)])
    p.box(8.4, 6, 10.6, 17.6)
    p.box(18.4, 4, 20.6, 15.4)


def pad(p):
    p.box(1.8, 6.5, 22.2, 17.5, 5.5)
    p.box(5, 11, 10.4, 13, 0.4, 0)
    p.box(6.7, 9.3, 8.7, 14.7, 0.4, 0)
    p.dot(15.2, 13.4, 1.35, 0)
    p.dot(18.2, 10.6, 1.35, 0)


def term(p):
    p.line([(4.5, 6.5), (10, 12), (4.5, 17.5)], 2.6)
    p.line([(12.5, 17.5), (19.5, 17.5)], 2.6)


def globe(p):
    p.dot(12, 12, 9.6)
    p.dot(12, 12, 7.8, 0)
    p.d.ellipse(p.s(7.2, 2.4, 16.8, 21.6), outline=255, width=round(1.7 * p.k))
    p.line([(3.4, 9), (20.6, 9)], 1.7)
    p.line([(3.4, 15), (20.6, 15)], 1.7)


def back(p):
    p.line([(14.5, 5.5), (8, 12), (14.5, 18.5)], 2.8)


def plus(p):
    p.line([(12, 5.5), (12, 18.5)], 2.8)
    p.line([(5.5, 12), (18.5, 12)], 2.8)


def minus(p):
    p.line([(5.5, 12), (18.5, 12)], 2.8)


def cube(p):
    p.poly([(12, 2), (21, 7), (12, 12), (3, 7)])
    p.poly([(2.6, 8.8), (11.1, 13.6), (11.1, 22.4), (2.6, 17.4)])
    p.poly([(21.4, 8.8), (12.9, 13.6), (12.9, 22.4), (21.4, 17.4)])


def watch(p):
    p.box(8, 1.5, 16, 22.5, 1.5)
    p.dot(12, 12, 8.4)
    p.dot(12, 12, 6.2, 0)
    p.line([(12, 8.6), (12, 12.2), (14.4, 13.6)], 1.7)


def quilt(p):
    for i in range(3):
        for j in range(3):
            if (i, j) in ((0, 0), (1, 0), (2, 1), (1, 2), (0, 2)):
                p.box(2.6 + i * 6.5, 2.6 + j * 6.5, 8.4 + i * 6.5, 8.4 + j * 6.5, 1.3)
            else:
                p.box(2.6 + i * 6.5, 2.6 + j * 6.5, 8.4 + i * 6.5, 8.4 + j * 6.5, 1.3)
                p.box(4.2 + i * 6.5, 4.2 + j * 6.5, 6.8 + i * 6.5, 6.8 + j * 6.5, 0.4, 0)


def curve(p, f, w=2.6, x0=2.5, x1=21.5):
    p.line([(x0 + (x1 - x0) * i / 60, f(i / 60)) for i in range(61)], w)


def wave(p):
    curve(p, lambda t: 12 - 6.4 * math.sin(t * 2 * math.pi) * (0.55 + 0.45 * math.cos(t * 4 * math.pi)))
    p.dot(2.8, 12, 1.9)
    p.dot(21.2, 12, 1.9)


def keys(p):
    p.box(2.5, 4, 21.5, 20, 2.2)
    for x in (8.4, 14.6):
        p.box(x, 4, x + 1, 20, 0, 0)
        p.box(x - 1.5, 4, x + 2.5, 13.2, 0.6, 0)


def bars(p):
    for i, h in enumerate((4, 8.5, 5.5, 9.5, 3)):
        p.box(2.8 + i * 4, 12 - h, 5.2 + i * 4, 12 + h, 1.2)


def boat(p):
    p.poly([(3, 16.5), (21, 16.5), (17.5, 21), (6.5, 21)])
    p.poly([(9.5, 14.6), (9.5, 2), (20.5, 14.6)])
    p.poly([(7.8, 14.6), (7.8, 7), (3.6, 14.6)])


def sloop(p):
    p.poly([(2.6, 17), (21.4, 17), (18.6, 21), (6, 21)])
    p.poly([(11, 15.2), (11, 2), (3.4, 15.2)])
    p.poly([(13, 15.2), (13, 4), (18.8, 15.2)])


def clip(p):
    p.line([(2.8, 12), (5.6, 5.5), (10.2, 5.5), (13.8, 18.5), (18.4, 18.5), (21.2, 12)], 2.6)


def flake(p):
    for i in range(6):
        a = i * math.pi / 3 + math.pi / 6
        c, s = math.cos(a), math.sin(a)
        at = lambda u, v: (12 + u * c - v * s, 12 + u * s + v * c)
        p.line([(12, 12), at(9.8, 0)], 2)
        p.line([at(8.6, 2.9), at(5.6, 0), at(8.6, -2.9)], 1.8)


def tracks(p):
    for i, (a, b) in enumerate(((2.8, 12), (8, 21.2), (2.8, 9.4), (12, 18))):
        p.box(a, 3.4 + i * 4.6, b, 6.6 + i * 4.6, 1.6)


def arcs(p):
    p.dot(12, 12, 9.6)
    p.dot(12, 12, 7.7, 0)
    p.dot(12, 12, 5.8)
    p.dot(12, 12, 4, 0)
    p.dot(12, 12, 2.2)


def knob(p):
    p.d.arc(p.s(2.2, 3, 21.8, 22.6), 135, 405, fill=255, width=round(2 * p.k))
    p.dot(12, 12.8, 6.2)
    p.line([(12, 12.8), (15, 9.2)], 1.9, 0)


def faders(p):
    for i, y in enumerate((8, 15, 6, 12)):
        x = 4.2 + i * 5.2
        p.box(x - 0.8, 3, x + 0.8, 21, 0.8)
        p.box(x - 2.3, y - 1.9, x + 2.3, y + 1.9, 1)


def dots(p):
    for i in range(4):
        for j in range(4):
            p.dot(4.2 + i * 5.2, 4.2 + j * 5.2, 2.1 if (i * 3 + j * 5) % 7 in (0, 3, 5) else 1.2)


def moon(p):
    p.dot(11.5, 12.5, 9)
    p.dot(15.6, 9, 7.6, 0)


ICONS = [apps, gear, chip, note, pad, term, globe, back, plus, minus, cube, watch,
         quilt, wave, keys, bars, boat, sloop, clip, flake, tracks, arcs, knob, faders, dots, moon]


def main():
    n = font("f_clock", BOLD, 92, "0", ":", tabular=52)
    n += font("f_title", BOLD, 23, " ", "~")
    n += font("f_body", BOLD, 16, " ", "~")
    n += font("f_small", REG, 14, " ", "~")
    for size, tag in ((26, "s"), (60, "l")):
        for fn in ICONS:
            p = Pen(size)
            fn(p)
            b = pack(p.done())
            n += len(b)
            dump("%s_%s" % (fn.__name__, tag), b)
    out.append("mo_mask_t g_icon[ICONS][2] = {")
    for fn in ICONS:
        out.append("    {{26, 26, %s_s}, {60, 60, %s_l}}," % (fn.__name__, fn.__name__))
    out.append("};")
    out.append("const char *const g_icon_name[ICONS] = {%s};" % ", ".join('"%s"' % fn.__name__ for fn in ICONS))
    with open(os.path.join(HERE, "res.c"), "w", newline="\n") as f:
        f.write("\n".join(out) + "\n")
    with open(os.path.join(HERE, "res.h"), "w", newline="\n") as f:
        f.write("/* Made by mkres.py; do not edit. */\n#ifndef GLIDE_RES_H\n#define GLIDE_RES_H\n#include \"mo.h\"\n"
                "extern mo_font_t f_clock, f_title, f_body, f_small;\nenum {\n    "
                + ", ".join("IC_" + fn.__name__.upper() for fn in ICONS) + ", ICONS\n};\n"
                "/* 26 and 60 pixels */\nextern mo_mask_t g_icon[ICONS][2];\nextern const char *const g_icon_name[ICONS];\n#endif\n")
    print(n, "bytes of pictures")


main()
