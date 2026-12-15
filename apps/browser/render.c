/*
 * ArgonOS browser - rendering.  See render.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "render.h"

#include <string.h>

void render_fill(fb_t *fb, int x, int y, int w, int h, uint32_t rgb)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fb->w) w = fb->w - x;
    if (y + h > fb->h) h = fb->h - y;
    if (w <= 0 || h <= 0) return;
    uint16_t c = rgb565(rgb);
    for (int j = 0; j < h; j++) {
        uint16_t *row = fb->px + (size_t)(y + j) * fb->stride + x;
        for (int i = 0; i < w; i++) row[i] = c;
    }
}

static inline uint16_t blend(uint16_t bg, uint32_t fg, int a /* 0..15 */)
{
    int br = (bg >> 11) & 31, bgc = (bg >> 5) & 63, bb = bg & 31;
    int fr = (int)(fg >> 19) & 31, fgc = (int)(fg >> 10) & 63, fb = (int)(fg >> 3) & 31;
    br += (fr - br) * a / 15;
    bgc += (fgc - bgc) * a / 15;
    bb += (fb - bb) * a / 15;
    return (uint16_t)((br << 11) | (bgc << 5) | bb);
}

static void draw_glyph(fb_t *fb, const font_face_t *f, const font_glyph_t *g,
                       int x, int y_base, uint32_t rgb, int clip_right)
{
    int gx = x + g->x0, gy = y_base + g->y0;
    int rowbytes = (g->w + 1) / 2;
    const uint8_t *bits = f->bits + g->off;
    for (int j = 0; j < g->h; j++) {
        int yy = gy + j;
        if (yy < 0 || yy >= fb->h) continue;
        uint16_t *row = fb->px + (size_t)yy * fb->stride;
        const uint8_t *src = bits + j * rowbytes;
        for (int i = 0; i < g->w; i++) {
            int xx = gx + i;
            if (xx < 0 || xx >= fb->w || xx >= clip_right) continue;
            int a = (i & 1) ? (src[i >> 1] & 15) : (src[i >> 1] >> 4);
            if (a == 0) continue;
            row[xx] = a == 15 ? rgb565(rgb) : blend(row[xx], rgb, a);
        }
    }
}

int render_text(fb_t *fb, int x, int y_base, const font_face_t *f,
                const char *s, int len, uint32_t rgb, int clip_right)
{
    const char *p = s, *end = s + len;
    int x0 = x;
    while (p < end) {
        uint32_t cp = utf8_next(&p, end);
        if (cp == 0xAD || cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF) continue;
        const font_glyph_t *g = font_glyph(f, cp);
        if (x >= clip_right) break;
        if (g->w) draw_glyph(fb, f, g, x, y_base, rgb, clip_right);
        x += g->adv;
    }
    return x - x0;
}

static void hline(fb_t *fb, int x, int y, int w, uint32_t rgb)
{
    render_fill(fb, x, y, w, 1, rgb);
}

void render_page(fb_t *fb, const page_t *pg, int32_t scroll, const node_t *focus)
{
    render_fill(fb, 0, 0, fb->w, fb->h, 0xFFFFFF);
    int32_t top = scroll, bottom = scroll + fb->h;
    /* boxes first, in document order: backgrounds under their text */
    for (const frag_t *f = pg->first; f; f = f->next) {
        if (f->kind != FR_BOX) continue;
        if (f->y + f->h <= top || f->y >= bottom) continue;
        int y = (int)(f->y - scroll);
        if (f->has_bg) render_fill(fb, f->x, y, f->w, f->h, f->bg);
        if (f->border) {
            hline(fb, f->x, y, f->w, f->color);
            hline(fb, f->x, y + f->h - 1, f->w, f->color);
            render_fill(fb, f->x, y, 1, f->h, f->color);
            render_fill(fb, f->x + f->w - 1, y, 1, f->h, f->color);
        }
    }
    for (const frag_t *f = pg->first; f; f = f->next) {
        if (f->kind == FR_BOX) continue;
        int32_t fy = f->kind == FR_TEXT ? f->y - (f->face ? f->face->ascent : 0) : f->y;
        if (fy + f->h <= top || fy >= bottom) continue;
        int y = (int)(fy - scroll);
        int focused = focus && f->link == focus;
        if (focused) render_fill(fb, f->x - 2, y - 1, f->w + 4, f->h + 2, 0xFFE58A);
        if (f->kind == FR_TEXT) {
            int base = (int)(f->y - scroll);
            render_text(fb, f->x, base, f->face, f->text, f->len, f->color, fb->w);
            if (f->underline) hline(fb, f->x, base + 2, f->w, f->color);
            if (f->strike) hline(fb, f->x, base - f->face->ascent / 3, f->w, f->color);
        } else if (f->kind == FR_IMG) {
            render_fill(fb, f->x, y, f->w, f->h, f->bg);
            uint32_t frame = f->link ? 0x1A4FD6 : 0xC4C8CE;
            hline(fb, f->x, y, f->w, frame);
            hline(fb, f->x, y + f->h - 1, f->w, frame);
            render_fill(fb, f->x, y, 1, f->h, frame);
            render_fill(fb, f->x + f->w - 1, y, 1, f->h, frame);
            if (f->text && f->face) {
                int tx = f->x + 6;
                int base = y + (f->h < f->face->line + 6 ? f->face->ascent + 3
                                                         : f->h / 2 + f->face->ascent / 2);
                render_text(fb, tx, base, f->face, f->text, f->len,
                            f->link ? 0x1A4FD6 : f->color, f->x + f->w - 4);
            }
        }
    }
}
