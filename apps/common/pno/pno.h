/*
 * pno - a grand piano: the blow is a recording, what follows is reckoned.
 *
 * A string that was struck is a few dozen tones that die away, and what a
 * microphone hears of them is known to -20 dB of the wave itself, phase and
 * all, by two or three numbers a tone.  So of each recording only the first
 * tenths of a second are kept, and the rest is a table of tones (made by
 * tools/pno/).  All tones of all strings go into one spectrum and through one
 * inverse transform a frame, which is why a pedal full of notes costs little.
 *
 * Works at 22050 Hz: these recordings have nothing above 10 kHz that is
 * louder than -75 dB.  44100 comes out of a filter at the end.
 *
 * One thread calls everything.  No libm, no allocation, no division.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef PNO_H
#define PNO_H

#include <stdint.h>

#define PNO_RATE 22050
#define PNO_B 192               /* frames a block inside: 8.7 ms */
#define PNO_N 512               /* points of the transform */
#define PNO_W 5                 /* bins a tone is written to */
#define PNO_ROWS 256
#ifdef PNO_SMALL
#define PNO_HITS 6
#define PNO_CH 1
#else
#define PNO_HITS 16             /* blows sounding at once, each some .1 - .4 s */
#define PNO_CH 2
#endif

/* ---- the instrument: words of 32 bits, so that it may lie where only words are read ---- */
/* On a plain ESP32 it lies in flash beside the code.  There a load of a byte, of
 * 16 bits or into a register for fractions stops the program, and the emulator
 * does not mind (the CYD, 30 Dec 2026).  `volatile` keeps the compiler from making
 * such a load of a whole one; a fraction is kept as its bits: pno_f. */
#ifdef PNO_SMALL
typedef const volatile uint32_t pno_word;
#else
typedef const uint32_t pno_word;
#endif
static inline float pno_f(uint32_t bits) { union { uint32_t u; float f; } v; v.u = bits; return v.f; }
#define PNO_MAGIC 0x314F4E50u   /* PNO1 */
#define PNO_LAYERS 4
typedef struct {
    pno_word magic, words, zones, tones, modes, sum;
    pno_word vel[PNO_LAYERS];   /* pno_f: the velocity each layer was struck with */
    pno_word bits;              /* of a code: middle | side << 8 */
    pno_word first;             /* zones of the first piano; the rest are others', each from the lowest key on, without high ones of their own */
} pno_head;                     /* then zones */
typedef struct {
    pno_word key, tone, ntone, mode; /* first of its tones and modes */
    pno_word start, len;        /* samples: where the tones take over, how many are kept */
    pno_word level[PNO_LAYERS]; /* pno_f: loudness of the layers, for a blow between two */
    pno_word hit[PNO_LAYERS];   /* word where the recording begins */
} pno_zone;                     /* then all tones, all modes, the recordings */
/* a tone: Hz, by pno_f; how many modes.  Its modes: */
typedef struct {
    pno_word df_decay;          /* int16 1/256 Hz from the tone | uint16 log2(1/s) * 2048 + 16384 */
    pno_word side;              /* int8 left re, im, right re, im, /127 */
    pno_word amp[2];            /* four of 16 bits: level 9 bits of 3/16 dB below 1 | phase 7 bits */
} pno_mode;

/* ---- a room: eight lines that feed one another ---- */
#define PNO_LINES 8
#define PNO_HALL 4096           /* samples a line, a power of two */
typedef struct { int16_t line[PNO_LINES][PNO_HALL], pre[4][512]; float low[PNO_LINES]; uint32_t at; } pno_hall;

/* ---- a pad under it: see pno_pad.c ---- */
#ifdef PNO_SMALL
#define PNO_PADS 4
#define PNO_PAD_BITS 8
#define PNO_PAD_L 5
#else
#define PNO_PADS 8
#define PNO_PAD_BITS 9
#define PNO_PAD_L 6
#endif
#define PNO_PAD_T (1 << PNO_PAD_BITS)
typedef struct { uint8_t key, held, tab; float x, vel, step, slow; uint32_t ph[2]; } pno_padv; /* x: how far it has risen, 0..1 */
typedef struct {
    float    level, cut;        /* 0 off; 0..1: 120 Hz .. 8 kHz */
    float    attack, release;   /* seconds */
    float    lift, at_level, at_cut, a[PNO_CH], b[PNO_CH];
    int      sounds, rest;
    pno_padv v[PNO_PADS];
    int16_t  t[PNO_PAD_L][PNO_PAD_T + 1];
} pno_pad;
void pno_pad_init(pno_pad *q);

/* ---- what sounds ---- */
/* A mode in two halves: what changes every block, and what is only read.  In
 * memory outside the chip the second half is then never written back. */
typedef struct { float zr, zi; } pno_m;
typedef struct { float cr, ci; int8_t lr, li, rr, ri; } pno_c; /* a turn of it in a block; its sides, /127 */
typedef struct { uint8_t key, n, ear, no; int16_t bin; uint16_t row; float damp, hz; } pno_t; /* n modes; no: which of its zone; ear: how well it is heard, /16 */
typedef struct {
    uint8_t  on, key, zone, two;  /* two: between two layers */
    int8_t   step;              /* semitones from the recording */
    int16_t  wait;              /* samples until it begins */
    int32_t  out;               /* samples since it began */
    uint32_t at;                /* samples read of the recording */
    int32_t  phase;
    int      have;              /* in buf, not used yet */
    float    g[2], env, vel;
    struct { pno_word *w; uint32_t acc; int left, lay; float h[PNO_CH][8], q[PNO_CH];
#ifdef PNO_SMALL
        float c[9]; /* out of the flash, see pno_word */
#else
        const float *c;
#endif
    } s[2];
    float    buf[PNO_CH][16];
} pno_hit;

#define PNO_LOUD 40
typedef struct {
    pno_word *data; const pno_head *head; const pno_zone *zone; pno_word *tone; const pno_mode *mode;
    float    kern[PNO_ROWS][PNO_W];
    float    post[PNO_B];       /* half of the window, from its middle out */
    float    tw[PNO_N / 4 * 3 * 2];
    float    away[PNO_B];       /* how a recording leaves while its tones come */
    float    sinc[101 + 107][8]; /* a semitone up is 107/101, down 101/107 */
    uint16_t rev[PNO_N];
    float    z[PNO_N][2];
    float    tail[PNO_B][PNO_CH];
    float    mix[PNO_B + 16][PNO_CH]; /* 16: the past, for the filter to 44100 */
    float    up[8], low[PNO_CH];
    pno_hit  hit[PNO_HITS];
    pno_t   *t; pno_m *m; pno_c *c; int tmax, mmax, nt, nm; /* tones and modes that sound */
    uint8_t  down[88], held[88];
    float    lift, amount[88];  /* the pedal, 0..1; how much of the damper lies on a string */
    float    gain, floor, loud, lim;
    float    bright, room;      /* -1..1; 0..1 */
    struct { uint8_t key, next; } ring[PNO_HITS]; /* blows that other strings have yet to answer */
    float    answer;            /* how much they do: 1 as it is, 0 not at all */
    int      strings;           /* asked in a block, at most */
    pno_hall *hall;             /* the room, or none */
    pno_pad  *pad;              /* or none; set after pno_init */
    int      single;            /* set by the caller when time is short: a blow is one recording, not two */
    float    least;             /* the same: tones below this part of the loudest are let go of */
    uint32_t seed;
    int      nhit;
    uint16_t where[256][2];     /* the string `whose`: its tones by number, place in t + 1 and in m */
    int      whose;
    uint16_t hist[PNO_LOUD];    /* modes that sound, by loudness: 3 dB a step down from +6 */
    uint8_t  near[88];          /* the zone of a key */
    int      voice, swap;       /* which piano; on the way to it: 1 goes out, 2 comes in */
    float    phase[160];        /* sine of 128 places and a quarter more */
} pno;

int  pno_good(const void *data, uint32_t bytes);     /* is this an instrument */
/* t: room for nt tones; m and c: for nm modes, 20 bytes together; hall may be NULL */
void pno_init(pno *p, const void *data, pno_t *t, int nt, pno_m *m, pno_c *c, int nm, pno_hall *hall);
void pno_on(pno *p, int key, float vel, int at);     /* 21..108, 1..127, sample of the next block */
void pno_off(pno *p, int key);
void pno_pedal(pno *p, float lift);                  /* 0 down on the strings .. 1 off them */
void pno_quiet(pno *p);
int  pno_voices(const pno *p);                       /* how many pianos there are */
void pno_voice(pno *p, int which);                   /* another piano: what sounds is taken down within a block */
void pno_block(pno *p, float out[PNO_B][PNO_CH]);    /* 22050 Hz */
void pno_render(pno *p, int16_t *out, int twice);    /* PNO_B frames, or twice as many at 44100; always two sides */
int  pno_strings(const pno *p);                      /* how many sound */

#endif /* PNO_H */
