/* MUSICGEN - two small anti-aliased faces with Russian.  See host/mkfont.py.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0 */
#ifndef MG_FONT_H
#define MG_FONT_H
#include <stdint.h>
#ifdef MG_SMALL /* the pictures stay in flash, among the code, where only whole words can be read */
#define MG_FAR __attribute__((section(".cold_rodata.font"), aligned(4)))
static inline int mg_far(const uint8_t *p) { const uintptr_t a = (uintptr_t)p; return (int)(*(const volatile uint32_t *)(a & ~(uintptr_t)3) >> (a & 3) * 8 & 255); }
#else
#define MG_FAR
static inline int mg_far(const uint8_t *p) { return *p; }
#endif
typedef struct { uint16_t cp, off; uint8_t adv, w, h; int8_t x, y; } mg_glyph;
typedef struct { const uint8_t *bits; const mg_glyph *tab; uint8_t n, height; } mg_font;
extern const mg_font mg_font_small, mg_font_bold;
#endif
