/* MUSICGEN - inside mg_live.c and mg_live_run.c.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef MG_LIVE_I_H
#define MG_LIVE_I_H
#include "mg_live.h"
#include "mg_math.h"

/*
 * A sound: u16 length /16, u16 tones.  A tone: u16 points, u8 phase, u8 how
 * far ahead the right side is, u16 start /16, u16 pitch from 20 Hz, 6000 to
 * the octave, u8 level of the left and of the right in .4 dB; then points: u8
 * time /16, i8 cents, u8 left, u8 right.  They stand in the order they begin.
 * Noise, two tiers: u8 bands, each u16 points, u8 likeness of the sides,
 * points of u8 time in frames, u8 left, u8 right.
 */
#define SR 22050
#define B MGL_B
#ifdef MG_SMALL
#define NSIN 1024
#define SH 22  /* a phase to a place in the table */
#define OUTS 1 /* sides of the noise */
#else
#define NSIN 2048
#define SH 21
#define OUTS 2
#endif
#define STEP 32 /* a tone's level is a straight line this long */
#ifdef MG_SMALL
#define NB 20   /* bands of both tiers together, at most */
#else
#define NB 40
#endif
#define TAIL (1024 + B)

typedef struct { const uint8_t *p; uint16_t left, t0, t1; uint8_t l0, l1, r0, r1, co; } band; /* small: there are NB in every reader */
typedef struct { const uint8_t *p; int left, t0, t1; float f0, f1, l0, l1, r0, r1; uint32_t ph, dph; int16_t next; } ltone;
typedef struct {
    const uint8_t *tone;        /* the next one to begin */
    int      left, st, len;     /* tones to come; when it begins on the engine's clock, how long it is heard */
    float    from, rate;        /* where in the sound it begins, how fast it goes through it */
    float    w0, w1, dw;        /* the fade, before and after this turn */
    float    gl[2], gr[2], rev, dly, ifc, lev[2], weight, mv; /* gains for either tier; mv: how far up its noise has moved */
    int16_t  head;
    uint8_t  on, sharp;         /* sharp: begins with a stroke, not out of another round */
    band     b[NB];
    float    pl[NB], pr[NB];    /* the bands as they were last: the root of their power */
} reader;
typedef struct { int n, hop, lo, hi, nb, next; int8_t ia[128], ib[128]; float w[128], gain, fc[NB], cnt[NB], dl[NB], dr[NB]; } ltier; /* dl, dr: how dull a band is when nothing moves it */

/* what is touched for every sample */
typedef struct { float sn[NSIN + 1], db[257], re[256], im[256], o[OUTS][TAIL]; ltone tone[MGL_TONES]; } core;

struct mg_live {
    float   *sn, *db, *re, *im, (*o)[TAIL];
    ltone   *tone;
    float    rv, dl;            /* how much of the noise goes to the room and to the echo */
    ltier    t[2];
    reader   r[MGL_READERS];
    int16_t  free;
    int      nt, now;
    uint32_t rnd;
};

static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }
static inline float bend(float e) { return e * (2 - e); } /* two sounds crossing keep their loudness */
static int    r16(const uint8_t *p) { return p[0] | p[1] << 8; }

#if OUTS == 1
/* One side is heard where there are no two: the level both make together, half
 * a point of .4 dB off at most.  Whole words, for the table lies in flash. */
static inline int both(int a, int b)
{
    static const uint32_t less[6] = { 0x33221100u, 0x55544443u, 0x66666655u, 0x77777766u, 0x77777777u, 0x77777777u };
    const int d = a > b ? a - b : b - a, m = (a > b ? a : b) - (d < 48 ? (int)(less[d >> 3] >> (d & 7) * 4 & 15) : 7);
    return m < 0 ? 0 : m;
}
#define SIDES(l, r, p, q) (l) = (r) = both(p, q)
#else
#define SIDES(l, r, p, q) do { (l) = (p); (r) = (q); } while (0)
#endif

/* The browser version keeps its sounds at 22 050 Hz and plays them at the
 * page's rate, the left side through four points and the right one along
 * straight lines; both lose a little at the very top, and that is how these
 * sounds are known.  `q`: the square of the pitch in turns a sample. */
static inline float dull_l(float q) { return 1 + q * (-.4724f - 8.3747f * q); }
static inline float dull_r(float q) { return 1 + q * (-3.2611f + 3.7111f * q); }

#endif /* MG_LIVE_I_H */
