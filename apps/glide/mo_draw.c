/*
 * mo - shapes into pixels.  See mo.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "mo_i.h"

#pragma GCC optimize("O3")

/* RGB565 spread over a word with room above every channel: three at once. */
#define SPREAD 0x07E0F81Fu
static inline uint32_t spread(uint16_t c) { return (c | ((uint32_t)c << 16)) & SPREAD; }

/* a: 0..32 */
static inline void blend(uint16_t *p, uint32_t c, uint32_t a)
{
    uint32_t d = spread(*p);
    d = (d + (((c - d) * a) >> 5)) & SPREAD;
    *p = (uint16_t)(d | (d >> 16));
}

static inline uint16_t rgb565(uint32_t c)
{
    return (uint16_t)(((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x1Fu));
}

/* The colour of a row: four pixels that repeat, equal when it is flat. */
typedef struct { uint16_t c[4]; bool flat; } paint_t;

static const uint8_t k_bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

/*
 * A gradient's row, with the red and the blue in one word: pieces are narrow
 * and tall on a panel scanned by columns, so this runs thousands of times a
 * frame.
 */
static AG_HOT void row_paint(paint_t *o, const mo_node_t *n, int y, float per)
{
    const float    t = ((float)y + 0.5f - n->y) * per;
    const uint32_t k = t <= 0 ? 0 : t >= 256 ? 256 : (uint32_t)t;
    /* 0..255 times 256; dithered by sixteenths, the top of the range kept free for that */
    const uint32_t rb = ((n->rgb >> 16 & 255) * (256 - k) + (n->rgb2 >> 16 & 255) * k) >> 4 << 16 |
                        ((n->rgb & 255) * (256 - k) + (n->rgb2 & 255) * k) >> 4;
    const uint32_t g = ((n->rgb >> 8 & 255) * (256 - k) + (n->rgb2 >> 8 & 255) * k) >> 4;
    const uint8_t *d = k_bayer[y & 3];
    for (int i = 0; i < 4; i++) {
        uint32_t c = rb + d[i] * 0x00080008u, e = (g + d[i] * 4u) >> 6;
        if (c & 0x10000000u) c = (c & 0x0000FFFFu) | 0x0F800000u;
        if (c & 0x00001000u) c = (c & 0xFFFF0000u) | 0x00000F80u;
        if (e > 63) e = 63;
        o->c[i] = (uint16_t)((c >> 23 & 31) << 11 | e << 5 | (c >> 7 & 31));
    }
    o->flat = false;
}

void mo_paint_rows(const mo_node_t *n, mo_row_t *to)
{
    const float per = 256.0f / n->h;
    paint_t     c;
    for (int y = n->by0; y < n->by1; y++, to++) {
        row_paint(&c, n, y, per);
        memcpy(to, c.c, sizeof(*to));
    }
}

/* x0..x1-1 of a row whose pixel 0 is `row` */
static AG_HOT void span(uint16_t *row, int x0, int x1, const paint_t *c, uint32_t a)
{
    if (x0 >= x1 || a == 0) return;
    if (a < 32) {
        if (c->flat) {
            const uint32_t s = spread(c->c[0]);
            for (int x = x0; x < x1; x++) blend(row + x, s, a);
        } else {
            for (int x = x0; x < x1; x++) blend(row + x, spread(c->c[x & 3]), a);
        }
        return;
    }
    int x = x0;
    while (x < x1 && ((uintptr_t)(row + x) & 3u)) { row[x] = c->c[x & 3]; x++; }
    const uint32_t u = c->c[x & 3] | (uint32_t)c->c[(x + 1) & 3] << 16;
    const uint32_t v = c->c[(x + 2) & 3] | (uint32_t)c->c[(x + 3) & 3] << 16;
    uint32_t *w = (uint32_t *)(void *)(row + x);
    for (; x + 4 <= x1; x += 4) { *w++ = u; *w++ = v; }
    for (; x < x1; x++) row[x] = c->c[x & 3];
}

/* Solid rows y0..y1-1 of columns x0..x1-1, `c` moving on by `step` rows of colour with each. */
static AG_HOT void slab(const mo_part_t *p, int x0, int y0, int x1, int y1, const mo_row_t *c, int step)
{
    if (x0 >= x1) return;
    uint16_t *at = p->px + (y0 - p->y0) * p->w + (x0 - p->x0);
    for (int y = y0; y < y1; y++, at += p->w, c += step) {
        uint16_t *q = at;
        int       x = x0, n = x1 - x0;
        if ((uintptr_t)q & 3u) *q++ = c->c[x++ & 3], n--;
        const uint32_t u = c->c[x & 3] | (uint32_t)c->c[(x + 1) & 3] << 16;
        const uint32_t v = c->c[(x + 2) & 3] | (uint32_t)c->c[(x + 3) & 3] << 16;
        uint32_t *w = (uint32_t *)(void *)q;
        for (int i = n >> 2; i > 0; i--) { w[0] = u; w[1] = v; w += 2; }
        if (n & 2) *w++ = u;
        if (n & 1) *(uint16_t *)(void *)w = c->c[(x + n - 1) & 3];
    }
}

static inline uint32_t cover(float d, uint32_t a) /* d: outside by, pixels */
{
    const float k = 0.5f - d;
    return k <= 0 ? 0 : k >= 1 ? a : (uint32_t)(k * (float)a + 0.5f);
}

static AG_HOT void draw_box(const mo_node_t *n, const mo_part_t *p, int x0, int y0, int x1, int y1)
{
    const uint32_t a = (n->a + 4u) >> 3; /* 0..32 */
    const float hw = n->w * 0.5f, hh = n->h * 0.5f, cx = n->x + hw, cy = n->y + hh;
    const float r = mo_min(n->r, mo_min(hw, hh)), xc = hw - r;
    paint_t c;
    c.c[0] = c.c[1] = c.c[2] = c.c[3] = rgb565(n->rgb), c.flat = true;
    const bool  grad = n->rgb != n->rgb2;
    const mo_row_t *const rows = grad ? n->rows : NULL;
    const float per = 256.0f / n->h;
    /* between the corners every row is the same: worked out once */
    const int s0 = mo_ceil(cy - (hh - r) - 0.5f), s1 = mo_floor(cy + (hh - r) - 0.5f);
    const bool inner = (float)x0 + 0.5f >= cx - xc && (float)x1 - 0.5f <= cx + xc && hw >= 1; /* no corner in this piece */
    bool     known = false;
    int      kl = 0, ke = 0, ksl = 0, ksr = 0;
    uint32_t edge[2][3];
    const bool     fast = a >= 32 && (rows || !grad); /* many rows at once, where they are solid */
    const mo_row_t flat = {{c.c[0], c.c[0], c.c[0], c.c[0]}};
    int in0 = y1, in1 = y1;
    if (fast && inner) {
        in0 = mo_floor(n->y) + 1, in1 = mo_ceil(n->y + n->h - 1);
        if (in0 < y0) in0 = y0;
        if (in1 > y1) in1 = y1;
        if (in0 >= in1) in0 = in1 = y1;
    }
    for (int y = y0; y < y1; y++) {
        if (y == in0 && in0 < in1) {
            slab(p, x0, y, x1, in1, rows ? &rows[y - n->by0] : &flat, rows != NULL);
            y = in1 - 1;
            continue;
        }
        if (known && fast && y <= s1) {
            const int e1 = s1 + 1 < y1 ? s1 + 1 : y1;
            slab(p, ksl, y, ksr, e1, rows ? &rows[y - n->by0] : &flat, rows != NULL);
            if (kl < ksl || ksr < ke)
                for (int i = y; i < e1; i++) {
                    uint16_t *const row = p->px + (i - p->y0) * p->w - p->x0;
                    const uint16_t *const k = rows ? rows[i - n->by0].c : flat.c;
                    for (int x = kl; x < ksl; x++)
                        if (edge[0][x - kl]) blend(row + x, spread(k[x & 3]), edge[0][x - kl]);
                    for (int x = ksr; x < ke; x++)
                        if (edge[1][x - ksr]) blend(row + x, spread(k[x & 3]), edge[1][x - ksr]);
                }
            y = e1 - 1;
            continue;
        }
        uint16_t *row = p->px + (y - p->y0) * p->w - p->x0;
        if (rows) memcpy(c.c, &rows[y - n->by0], sizeof(c.c)), c.flat = false;
        else if (grad) row_paint(&c, n, y, per);
        const bool straight = y >= s0 && y <= s1;
        if (straight && known) {
            span(row, ksl, ksr, &c, a);
            for (int x = kl; x < ksl; x++)
                if (edge[0][x - kl]) blend(row + x, spread(c.c[x & 3]), edge[0][x - kl]);
            for (int x = ksr; x < ke; x++)
                if (edge[1][x - ksr]) blend(row + x, spread(c.c[x & 3]), edge[1][x - ksr]);
            continue;
        }
        const float qy = mo_abs((float)y + 0.5f - cy) - (hh - r);
        if (inner && qy < r - 0.5f) { span(row, x0, x1, &c, a); continue; }
        float xo, xi; /* half widths: anything at all, and solid */
        if (qy <= 0) {
            xo = hw + 0.5f, xi = hw - 0.5f;
        } else {
            if (qy >= r + 0.5f) continue;
            xo = xc + mo_sqrt((r + 0.5f) * (r + 0.5f) - qy * qy);
            xi = qy < r - 0.5f ? xc + mo_sqrt((r - 0.5f) * (r - 0.5f) - qy * qy) : -1;
        }
        int l = mo_floor(cx - xo), e = mo_ceil(cx + xo);
        if (l < x0) l = x0;
        if (e > x1) e = x1;
        int sl = e, sr = e; /* the solid middle, by pixels' centres */
        if (xi > 0) {
            sl = mo_ceil(cx - xi - 0.5f), sr = mo_floor(cx + xi - 0.5f) + 1;
            if (sl < l) sl = l;
            if (sr > e) sr = e;
            if (sl >= sr) sl = sr = e;
        }
        if (xi <= 0 && qy > 0) { /* a cap: the flat part of the edge is all one coverage */
            sl = mo_ceil(cx - xc - 0.5f), sr = mo_floor(cx + xc - 0.5f) + 1;
            if (sl < l) sl = l;
            if (sr > e) sr = e;
            if (sl < sr) span(row, sl, sr, &c, cover(qy - r, a));
            else sl = sr = e;
        } else if (sl < sr) {
            span(row, sl, sr, &c, a);
        }
        const bool keep = straight && qy <= 0 && sl - l <= 3 && e - sr <= 3;
        if (keep) known = true, kl = l, ke = e, ksl = sl, ksr = sr;
        for (int side = 0; side < 2; side++) {
            const int f = side ? sr : l, t = side ? e : sl;
            for (int x = f; x < t; x++) {
                const float qx = mo_abs((float)x + 0.5f - cx) - xc;
                const float d = qy <= 0 ? qx - r : qx <= 0 ? qy - r : mo_sqrt(qx * qx + qy * qy) - r;
                const uint32_t k = cover(d, a);
                if (keep) edge[side][x - f] = k;
                if (k) blend(row + x, spread(c.c[x & 3]), k);
            }
        }
    }
}

static AG_HOT void draw_ring(const mo_node_t *n, const mo_part_t *p, int x0, int y0, int x1, int y1)
{
    const uint32_t a = (n->a + 4u) >> 3, c = spread(rgb565(n->rgb));
    const float hw = n->w * 0.5f, hh = n->h * 0.5f, cx = n->x + hw, cy = n->y + hh, ht = n->s * 0.5f;
    const float r = mo_min(n->r, mo_min(hw, hh)), xc = hw - r;
    for (int y = y0; y < y1; y++) {
        uint16_t *row = p->px + (y - p->y0) * p->w - p->x0;
        const float qy = mo_abs((float)y + 0.5f - cy) - (hh - r);
        const float in = r - n->s - 0.5f; /* nothing of the ring is nearer the middle than this */
        int hole0 = x1, hole1 = x1;
        if (qy < in || (qy <= 0 && r <= n->s)) {
            float xi = qy <= 0 ? hw - n->s - 0.5f : xc + mo_sqrt(in * in - qy * qy);
            hole0 = mo_ceil(cx - xi - 0.5f), hole1 = mo_floor(cx + xi - 0.5f) + 1;
            if (hole0 < x0) hole0 = x0;
            if (hole0 > x1) hole0 = x1;
            if (hole1 < hole0) hole1 = hole0;
        }
        for (int x = x0; x < x1; x++) {
            if (x == hole0) {
                x = hole1;
                if (x >= x1) break;
            }
            const float qx = mo_abs((float)x + 0.5f - cx) - xc;
            const float d = qy <= 0 ? qx - r : qx <= 0 ? qy - r : mo_sqrt(qx * qx + qy * qy) - r;
            const uint32_t k = cover(mo_abs(d + ht) - ht, a);
            if (k) blend(row + x, c, k);
        }
    }
}

/* ---- letters and icons --------------------------------------------------- */

#define ROW_MAX 100

/* Columns i0..i1 of a row of a mask, a byte a pixel; there is an empty one before the first and after the last. */
static AG_HOT void unpack(uint8_t *o, const uint8_t *bits, int w, int h, int y, int i0, int i1)
{
    if (y < 0 || y >= h) { memset(o + i0, 0, (size_t)(i1 - i0 + 1)); return; }
    int i = i0;
    for (; i < 1; i++) o[i] = 0;
    const int  end = i1 < w ? i1 : w;
    uintptr_t  at = (uintptr_t)bits + (uint32_t)(y * ((w + 1) >> 1));
    uint32_t   n = (uint32_t)(at & 3) * 2 + (uint32_t)(i - 1); /* fours of bits, from a whole word on */
    at = (at & ~(uintptr_t)3) + (n >> 3) * 4, n &= 7;
    while (i <= end) {
        uint32_t v = mo_far_word((const void *)at);
        v = (v & 0x0F0F0F0Fu) << 4 | (v >> 4 & 0x0F0F0F0Fu); /* the left pixel is in the high half of a byte */
        for (v >>= n * 4; n < 8 && i <= end; n++, i++, v >>= 4) o[i] = (uint8_t)(v & 15);
        n = 0, at += 4;
    }
    for (; i <= i1; i++) o[i] = 0;
}

/* The mask with its top left corner at fx, fy, scaled by s. */
static AG_HOT void draw_mask(const mo_part_t *p, int x0, int y0, int x1, int y1, const uint8_t *bits, int w, int h,
                             float fx, float fy, float s, uint32_t c, uint32_t a)
{
    int l = mo_floor(fx - 0.5f), t = mo_floor(fy - 0.5f);
    const int l0 = l; /* columns are counted from here, whatever piece is being drawn */
    int e = mo_ceil(fx + (float)w * s + 0.5f), b = mo_ceil(fy + (float)h * s + 0.5f);
    if (l < x0) l = x0;
    if (t < y0) t = y0;
    if (e > x1) e = x1;
    if (b > y1) b = y1;
    if (l >= e || t >= b || w > ROW_MAX) return;

    const int ix = mo_floor(fx + 0.5f), iy = mo_floor(fy + 0.5f);
    if (s == 1 && mo_abs(fx - (float)ix) < 0.03f && mo_abs(fy - (float)iy) < 0.03f) { /* whole pixels */
        if (l < ix) l = ix;
        if (e > ix + w) e = ix + w;
        if (t < iy) t = iy;
        if (b > iy + h) b = iy + h;
        if (l >= e) return;
        uint32_t cov[16];
        for (uint32_t v = 0; v < 16; v++) cov[v] = (v * a * 17u + 128u) >> 8;
        const uint16_t full = (uint16_t)(c | c >> 16);
        for (int y = t; y < b; y++) {
            uint16_t *q = p->px + (y - p->y0) * p->w - p->x0 + l;
            uintptr_t at = (uintptr_t)bits + (uint32_t)((y - iy) * ((w + 1) >> 1));
            uint32_t  n = (uint32_t)(at & 3) * 2 + (uint32_t)(l - ix);
            at = (at & ~(uintptr_t)3) + (n >> 3) * 4, n &= 7;
            for (int left = e - l; left > 0; at += 4) { /* eight pixels in a word, and most words are empty */
                uint32_t v = mo_far_word((const void *)at);
                int      k = 8 - (int)n;
                if (k > left) k = left;
                left -= k;
                if (!v) { q += k, n = 0; continue; }
                v = ((v & 0x0F0F0F0Fu) << 4 | (v >> 4 & 0x0F0F0F0Fu)) >> n * 4, n = 0;
                for (; k; k--, q++, v >>= 4) {
                    const uint32_t o = cov[v & 15];
                    if (o == 32) *q = full;
                    else if (o) blend(q, c, o);
                }
            }
        }
        return;
    }
    uint8_t room[2][ROW_MAX + 4], *m[2] = {room[0], room[1]};
    const float inv = 1 / s;
    const int32_t du = (int32_t)(inv * 65536);
    const int32_t u0 = (int32_t)((((float)l0 + 0.5f - fx) * inv + 0.5f) * 65536); /* the empty column counts */
    int i0 = (u0 + (l - l0) * du) >> 16, i1 = ((u0 + (e - 1 - l0) * du) >> 16) + 1; /* what this piece needs */
    if (i0 < 0) i0 = 0;
    if (i1 > w + 1) i1 = w + 1;
    if (i0 > i1) return;
    int have = -1000;
    for (int y = t; y < b; y++) {
        const float v = ((float)y + 0.5f - fy) * inv - 0.5f;
        const int   j = mo_floor(v);
        const uint32_t kv = (uint32_t)((v - (float)j) * 16);
        if (j < -1 || j >= h) continue;
        if (j != have) {
            if (j == have + 1) { uint8_t *const t0 = m[0]; m[0] = m[1], m[1] = t0; }
            else unpack(m[0], bits, w, h, j, i0, i1);
            unpack(m[1], bits, w, h, j + 1, i0, i1);
            have = j;
        }
        uint16_t *row = p->px + (y - p->y0) * p->w - p->x0;
        int32_t u = u0 + (l - l0) * du;
        for (int x = l; x < e; x++, u += du) {
            if (u < 0) continue;
            const int i = u >> 16;
            if (i > w) break;
            const uint32_t ku = (uint32_t)(u >> 12) & 15u;
            const uint32_t top = m[0][i] * (16 - ku) + m[0][i + 1] * ku;
            const uint32_t bot = m[1][i] * (16 - ku) + m[1][i + 1] * ku;
            const uint32_t k = top * (16 - kv) + bot * kv; /* 0..15*256 */
            if (k > 100) blend(row + x, c, (k * a * 17u + 32768u) >> 16);
        }
    }
}

static AG_HOT void draw_text(const mo_node_t *n, const mo_part_t *p, int x0, int y0, int x1, int y1)
{
    const mo_font_t *f = n->res;
    const uint32_t a = (n->a + 4u) >> 3, c = spread(rgb565(n->rgb));
    float pen = n->x;
    for (const char *s = n->text; *s; s++) {
        uint8_t ch = (uint8_t)*s;
        if (ch < f->first || ch > f->last) ch = f->first;
        const mo_glyph_t g = mo_glyph(f, ch - f->first);
        const float gx = pen + (float)g.bx * n->s;
        pen += (float)g.adv * n->s;
        if (gx > (float)x1) break;
        if (g.w && gx + (float)g.w * n->s + 1 >= (float)x0)
            draw_mask(p, x0, y0, x1, y1, f->bits + g.at, g.w, g.h, gx, n->y + (float)g.by * n->s, n->s, c, a);
    }
}

AG_HOT void mo_draw_node(const mo_node_t *n, const mo_part_t *p)
{
    const int x0 = n->bx0 > p->x0 ? n->bx0 : p->x0, x1 = n->bx1 < p->x1 ? n->bx1 : p->x1;
    const int y0 = n->by0 > p->y0 ? n->by0 : p->y0, y1 = n->by1 < p->y1 ? n->by1 : p->y1;
    if (x0 >= x1 || y0 >= y1) return;
    switch (n->kind) {
        case MO_BOX: draw_box(n, p, x0, y0, x1, y1); break;
        case MO_RING: draw_ring(n, p, x0, y0, x1, y1); break;
        case MO_TEXT: draw_text(n, p, x0, y0, x1, y1); break;
        default: {
            const mo_mask_t *m = n->res;
            draw_mask(p, x0, y0, x1, y1, m->bits, m->w, m->h, n->x, n->y, n->s, spread(rgb565(n->rgb)),
                      (n->a + 4u) >> 3);
        }
    }
}
