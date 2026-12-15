/*
 * ArgonOS browser - anti-aliased bitmap fonts (generated into font_data.c).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_FONT_H
#define BROWSER_FONT_H

#include <stdint.h>

typedef struct {
    uint16_t cp;      /* code point                                  */
    uint8_t adv;      /* advance in pixels                           */
    uint8_t w, h;     /* bitmap box                                  */
    int8_t x0, y0;    /* box offset from the pen on the baseline     */
    uint32_t off;     /* into the face's 4-bit bitmap, rows byte-padded */
} font_glyph_t;

typedef struct {
    uint8_t size;     /* nominal pixel size                          */
    uint8_t bold;
    uint8_t ascent, descent;
    uint8_t line;     /* line height                                 */
    uint16_t count;
    const font_glyph_t *glyphs;
    const uint8_t *bits;
} font_face_t;

#ifdef FONT_PACKED
/* the bitmaps come deflated (font_data_z.c) and are inflated at start */
extern font_face_t font_faces[];
int font_unpack(void);
#else
extern const font_face_t font_faces[];
#endif
extern const int font_face_count;

/* The face nearest to `px` pixels in the given weight. */
const font_face_t *font_pick(int px, int bold);

/* The glyph for a code point, or the replacement box. */
const font_glyph_t *font_glyph(const font_face_t *f, uint32_t cp);

/* Width of a UTF-8 run in pixels. */
int font_width(const font_face_t *f, const char *s, int len);

#endif
