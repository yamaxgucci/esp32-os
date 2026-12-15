/*
 * ArgonOS browser - font lookup and measuring.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "font.h"
#include "html.h"

const font_face_t *font_pick(int px, int bold)
{
    const font_face_t *best = &font_faces[0];
    int bestd = 1000;
    for (int i = 0; i < font_face_count; i++) {
        const font_face_t *f = &font_faces[i];
        if ((f->bold != 0) != (bold != 0)) continue;
        int d = f->size - px;
        if (d < 0) d = -d * 2 + 1; /* prefer rounding up: legibility */
        if (d < bestd) {
            bestd = d;
            best = f;
        }
    }
    return best;
}

const font_glyph_t *font_glyph(const font_face_t *f, uint32_t cp)
{
    if (cp == 0xA0) cp = ' ';
    if (cp == 0x2009 || cp == 0x2002 || cp == 0x2003 || cp == 0x200A || cp == 0x202F) cp = ' ';
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint16_t c = f->glyphs[mid].cp;
        if (c == cp) return &f->glyphs[mid];
        if (c < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    if (cp != 0xFFFD) return font_glyph(f, 0xFFFD);
    return font_glyph(f, '?');
}

int font_width(const font_face_t *f, const char *s, int len)
{
    const char *p = s, *end = s + len;
    int w = 0;
    while (p < end) {
        uint32_t cp = utf8_next(&p, end);
        if (cp == 0xAD || cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF) continue;
        w += font_glyph(f, cp)->adv;
    }
    return w;
}
