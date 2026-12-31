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
    uint8_t  kind, a;
    int16_t  cx0, cy0, cx1, cy1; /* the cut */
    int16_t  bx0, by0, bx1, by1; /* what it can touch, already cut; x1, y1 are past the end */
} mo_node_t;

/* A piece of the glass being drawn. */
typedef struct {
    uint16_t *px; /* the pixel x0, y0 */
    int       x0, y0, x1, y1, w;
} mo_part_t;

void mo_draw_node(const mo_node_t *n, const mo_part_t *p);
#endif
