/*
 * ArgonOS browser - drawing a laid-out page into an RGB565 frame.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_RENDER_H
#define BROWSER_RENDER_H

#include "layout.h"

typedef struct {
    uint16_t *px;
    int w, h, stride;   /* stride in pixels */
} fb_t;

/* Draw the page rows [scroll, scroll + fb->h) into fb.  `focus` is the link
 * the keyboard is on, drawn highlighted (NULL for none). */
void render_page(fb_t *fb, const page_t *pg, int32_t scroll, const node_t *focus);

/* Text and boxes for the browser's own chrome (address bar, status). */
void render_fill(fb_t *fb, int x, int y, int w, int h, uint32_t rgb);
int render_text(fb_t *fb, int x, int y_baseline, const font_face_t *f,
                const char *s, int len, uint32_t rgb, int clip_right);

static inline uint16_t rgb565(uint32_t c)
{
    return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
}

#endif
