/*
 * mo - a small engine for an interface that moves.
 *
 * The caller describes the whole screen every frame, as a list of shapes from
 * the bottom to the top.  The engine compares it with the list of the frame
 * before, finds the 16x16 cells of the glass where something is different, and
 * draws and sends only those.  Nobody has to say what changed, and a screen
 * that stands still costs nothing.
 *
 * There is no frame buffer.  A run of cells is drawn into a few kilobytes of
 * internal memory and handed to gfx->present, one core drawing the next run
 * while the other's is on the wire.
 *
 * Positions are fractions of a pixel and edges are smoothed: slow motion that
 * steps by whole pixels is seen as trembling.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef MO_H
#define MO_H

#include <argon/argon.h>
#include <argon/libc.h>

#define MO_TICK_US 16667u

/* ---- pictures: 4 bits of coverage a pixel, rows padded to a byte ---------- */

/*
 * Letters and icons are ninety kilobytes, which a board without PSRAM does not
 * have: they stay in flash, among the code, and there only whole words can be
 * read (mo_far_word in mo_i.h).
 */
#define MO_FAR __attribute__((section(".cold_rodata.mo"), aligned(4)))

typedef struct {
    int8_t   bx, by; /* from the pen and the baseline to the top left corner */
    uint8_t  w, h, adv;
    uint32_t at;
} mo_glyph_t;

typedef struct {
    uint8_t           first, last, asc, desc;
    const mo_glyph_t *g;
    const uint8_t    *bits;
} mo_font_t;

typedef struct {
    uint8_t        w, h;
    const uint8_t *bits;
} mo_mask_t;

/* After mo_open: into PSRAM, on a board that has it. */
void mo_keep_font(mo_font_t *f);
void mo_keep_mask(mo_mask_t *m);

/* ---- springs ------------------------------------------------------------- */

typedef struct { float x, v, to; } mo_spring_t;
/* One sixtieth of a second of a spring, solved exactly; eps is "arrived". */
typedef struct { float a, b, c, d, eps; } mo_feel_t;

/* `period`: seconds of one swing without damping.  damping 1: no overshoot. */
mo_feel_t mo_feel(float period, float damping, float eps);
/* Steps by mo_steps() sixtieths; true while it still moves. */
bool        mo_run(mo_spring_t *s, const mo_feel_t *f);
static inline void mo_set(mo_spring_t *s, float x) { s->x = s->to = x; s->v = 0; }

float mo_exp(float x);
float mo_sin(float x);
static inline float mo_abs(float x) { return x < 0 ? -x : x; }
static inline float mo_min(float a, float b) { return a < b ? a : b; }
static inline float mo_max(float a, float b) { return a > b ? a : b; }
static inline float mo_01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static inline float mo_mix(float a, float b, float t) { return a + (b - a) * t; }
/* Where x is between a and b, 0..1, soft at both ends. */
static inline float mo_smooth(float a, float b, float x)
{
    const float t = mo_01((x - a) / (b - a));
    return t * t * (3 - 2 * t);
}
static inline int mo_floor(float x) { const int i = (int)x; return i - (x < (float)i); }
static inline int mo_ceil(float x) { const int i = (int)x; return i + (x > (float)i); }
static inline float mo_round(float x) { return (float)mo_floor(x + 0.5f); }
static inline float mo_sqrt(float x)
{
    if (x <= 0) return 0;
    union { float f; uint32_t u; } n = {x};
    n.u = 0x5f375a86u - (n.u >> 1);
    n.f *= 1.5f - 0.5f * x * n.f * n.f;
    n.f *= 1.5f - 0.5f * x * n.f * n.f;
    return x * n.f;
}

/* ---- the picture of one frame -------------------------------------------- */

/* What the shapes that follow go through: moved, scaled, faded and cut. */
typedef struct {
    float   ox, oy, s, a;
    int16_t x0, y0, x1, y1;
} mo_view_t;
extern mo_view_t mo_view;

/*
 * `id` says which shape this was in the frame before; unique in a frame.
 * Colours are 0xRRGGBB, alpha 0..1.
 */
void mo_box(uint32_t id, float x, float y, float w, float h, float r, uint32_t rgb, float a);
/* The colour runs from rgb at the top to rgb2 at the bottom, dithered. */
void mo_grad(uint32_t id, float x, float y, float w, float h, float r, uint32_t rgb, uint32_t rgb2, float a);
/* An outline `t` thick, inside the box. */
void mo_ring(uint32_t id, float x, float y, float w, float h, float r, float t, uint32_t rgb, float a);
/* `y` is the baseline; align 0: from x, 1: around x, 2: up to x. */
void  mo_text(uint32_t id, const mo_font_t *f, const char *s, float x, float y, uint32_t rgb, float a, int align);
float mo_text_w(const mo_font_t *f, const char *s);
/* Centred on x, y; `size` is the side it is drawn at. */
void mo_icon(uint32_t id, const mo_mask_t *m, float x, float y, float size, uint32_t rgb, float a);

/* ---- frames -------------------------------------------------------------- */

typedef struct {
    uint32_t ticks, drawn, skipped, px, runs;
    uint32_t draw_us, send_us, build_us;
    uint32_t wait_us; /* for the panel's scan to go past */
    uint32_t slow;    /* pictures that came more than two refreshes after the last */
    uint32_t torn;    /* pieces the scan met while they were being written */
    uint32_t off_us;  /* the furthest the panel's clock was from where we had it */
    uint16_t last_us;
    bool     reset;
} mo_stats_t;
#define MO_TIMES 1024
extern mo_stats_t mo_stats;
extern uint16_t  *mo_times; /* each frame drawn, us */
extern uint16_t  *mo_shadow; /* a copy of the glass, when somebody wants one */
extern int        mo_w, mo_h;
extern bool       mo_all;       /* send the whole glass every frame (a test) */
extern bool       mo_two_cores;
extern bool       mo_small; /* the board has no PSRAM: shorter lists, smaller buffers; known after mo_open */
extern bool       mo_sync; /* follow the panel's own clock, if it tells; set before mo_open */

void  mo_light(bool on); /* the panel; what was on it is gone after */
void *mo_get(size_t n); /* zeroed, wherever there is room; ag_free */
bool mo_open(void);  /* takes the display and the memory, starts the second core */
void mo_close(void); /* gives all of it back */
void mo_pause(bool on); /* while another slot is in front */
void mo_begin(void);
/* Draws and sends the difference; true when there was any. */
bool mo_end(void);
/* Waits for the next frame of the panel to begin, or the next sixtieth of a second.  `idle`: it has been still. */
void     mo_wait(bool idle);
int      mo_steps(void); /* sixtieths since the last frame, 1..4 */
void     mo_repaint(void);
uint32_t mo_period(void); /* a frame, us */
uint32_t mo_beat(void);   /* when this frame began, us: evenly spaced, as mo_now() at its work is not */
uint32_t mo_now(void);

#endif
