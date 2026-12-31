/* mo, between its own two files.  SPDX-License-Identifier: Apache-2.0 */
#ifndef MO_I_H
#define MO_I_H
#include "mo.h"

enum { MO_BOX, MO_RING, MO_TEXT, MO_ICON };

typedef struct {
    uint32_t id, rgb, rgb2, hash;
    float    x, y, w, h, r, s; /* on the glass; s: scale of letters, thickness of a ring */
    const void *res;
    const char *text;
    const void *rows; /* of a gradient, worked out for this picture; or NULL */
    uint8_t  kind, a;
    int16_t  cx0, cy0, cx1, cy1; /* the cut */
    int16_t  bx0, by0, bx1, by1; /* what it can touch, already cut; x1, y1 are past the end */
} mo_node_t;

static inline uint32_t mo_far_word(const void *p) { return *(const volatile uint32_t *)p; }

static inline mo_glyph_t mo_glyph(const mo_font_t *f, int i)
{
    union { uint32_t w[3]; mo_glyph_t g; } u;
    const uint32_t *p = (const uint32_t *)(const void *)&f->g[i];
    for (int k = 0; k < 3; k++) u.w[k] = mo_far_word(p + k);
    return u.g;
}
_Static_assert(sizeof(mo_glyph_t) == 12, "mo_glyph reads three words");

/* A piece of the glass being drawn. */
typedef struct {
    uint16_t *px; /* the pixel x0, y0 */
    int       x0, y0, x1, y1, w;
} mo_part_t;

typedef struct { uint16_t c[4]; } mo_row_t;
void mo_paint_rows(const mo_node_t *n, mo_row_t *to); /* rows by0..by1 of a gradient */
void mo_draw_node(const mo_node_t *n, const mo_part_t *p);
#endif
