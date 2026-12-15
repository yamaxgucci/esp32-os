/*
 * ArgonOS browser - layout: the styled tree into a display list.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_LAYOUT_H
#define BROWSER_LAYOUT_H

#include "css.h"
#include "font.h"

enum { FR_TEXT, FR_BOX, FR_IMG, FR_RULE };

typedef struct frag {
    struct frag *next;
    int16_t x, w, h;
    int32_t y;               /* pages are taller than 32767 px */
    uint8_t kind;
    uint8_t underline, strike;
    uint8_t border;          /* FR_BOX: draw a frame */
    uint8_t has_bg;          /* FR_BOX: fill */
    uint32_t color, bg;
    const font_face_t *face; /* FR_TEXT */
    const char *text;        /* FR_TEXT: UTF-8; FR_IMG: the caption */
    int16_t len;
    node_t *link;            /* the <a> it belongs to, if any */
} frag_t;

typedef struct {
    frag_t *first, *last;
    int32_t height;          /* of the whole page */
    int width;
    int frags;
    node_t **links;          /* every link (and button), in order, for focus */
    int nlinks;
    arena_t arena;           /* the frags: laid out again, they go together */
    uint16_t gen;            /* this layout's number (node_t.lgen) */
} page_t;

/* Something Enter can act on: a link, or (for scripts) a button and the like. */
int layout_activatable(const node_t *n);

int layout_page(page_t *pg, doc_t *doc, int width);
void layout_free(page_t *pg);

#endif
