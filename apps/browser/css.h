/*
 * ArgonOS browser - styles: the cascade, for the properties that decide
 * blocks, columns and how text looks.  Everything decorative is parsed past.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_CSS_H
#define BROWSER_CSS_H

#include "html.h"

enum {
    D_INLINE, D_BLOCK, D_NONE, D_INLINE_BLOCK, D_LIST_ITEM, D_TABLE, D_ROW,
    D_CELL, D_FLEX, D_GRID, D_CONTENTS
};
enum { WS_NORMAL, WS_PRE, WS_NOWRAP, WS_PRE_WRAP };
enum { TA_LEFT, TA_CENTER, TA_RIGHT, TA_JUSTIFY };
enum { LS_DISC, LS_DECIMAL, LS_NONE, LS_SQUARE, LS_CIRCLE };
enum { POS_STATIC, POS_RELATIVE, POS_ABSOLUTE, POS_FIXED, POS_STICKY };

/* A length as written: px already resolved, or a percentage of the
 * containing block, or auto / none. */
#define LEN_AUTO (-32768)
#define LEN_PCT_FLAG 0x4000 /* value is percent*64 | flag in `pct` */

typedef struct {
    int16_t v;      /* px, or percent * 10 when pct */
    uint8_t pct;
    uint8_t set;
} len_t;

typedef struct style {
    uint8_t display;
    uint8_t font_px;
    uint8_t bold, italic, underline, strike, mono;
    uint8_t white_space;
    uint8_t text_align;
    uint8_t list_style;
    uint8_t flex_row;       /* flex-direction: row */
    uint8_t flex_wrap;
    uint8_t hidden;         /* visibility: hidden */
    uint8_t position;
    uint8_t floating;       /* float: left/right */
    uint8_t grid_cols;      /* tracks in grid-template-columns, 0 unknown */
    uint8_t uppercase;
    uint8_t clipped;        /* sr-only, clip, height 0 + overflow hidden ... */
    uint32_t color;         /* 0xRRGGBB */
    uint32_t bg;            /* 0xRRGGBB, valid if has_bg */
    uint8_t has_bg;
    uint8_t border_w;       /* any border, px (drawn as a thin frame) */
    uint32_t border_color;
    int16_t line_px;        /* line height, 0 = from the font */
    len_t margin[4], padding[4]; /* top right bottom left */
    len_t width, max_width, min_width, height, max_height;
    len_t left, top;
    int16_t flex_grow;      /* x100 */
    len_t flex_basis;
    int16_t order;
} style_t;

typedef struct css_sheet css_sheet_t;

typedef struct {
    int viewport_w, viewport_h;
    css_sheet_t *sheets;    /* author sheets, in document order */
    int rules, sheets_n;
    int scripting;          /* scripts run: <noscript> is not shown */
} css_ctx_t;

void css_init(css_ctx_t *c, int vw, int vh);
/* Add an author stylesheet (text of a <style> or a fetched .css). */
int css_add_sheet(css_ctx_t *c, arena_t *a, const char *text, size_t len);
/* Compute style for every element of the document. */
int css_compute(css_ctx_t *c, doc_t *doc);
void css_free(css_ctx_t *c);

/* A selector list, for querySelector and matches(); parsed into `a`.
 * NULL when nothing in it parses. */
typedef struct css_sel css_sel_t;
css_sel_t *css_sel_parse(arena_t *a, const char *text, size_t len);
int css_sel_match(const css_sel_t *sel, const node_t *n);

/* Resolve a length against a containing size. */
int len_px(len_t l, int container, int if_auto);

#endif
