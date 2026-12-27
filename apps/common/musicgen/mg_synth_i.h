/*
 * MUSICGEN - what mg_synth.c (every block, in fast memory) and mg_note.c (once
 * a note or once a piece, anywhere) both know of the instrument.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MG_SYNTH_I_H
#define MG_SYNTH_I_H
#include "mg_live.h"
#include "mg_synth.h"
#include "mg_math.h"

#define DT ((float)MG_BLOCK / MG_RATE)
#define PI2 6.2831853f
#ifdef MG_SMALL
#define MAXV 18
typedef int16_t csample; /* the chorus line */
#define CIN(x) i16(x)
#define COUT F16
#else
#ifdef MG_WIDE
#define MAXV 88 /* as many as in the browser version */
#else
#define MAXV 32
#endif
typedef float csample;
#define CIN(x) (x)
#define COUT 1.0f
#endif
#define MAXC (MG_DECKS * MG_DECK)
#define B MG_BLOCK

enum { SAW, SQ, SIN, TRI, ORG, PULSE, STEPS, NOISE, CRACK };
enum { SLIDE = 1, ACC = 2 };

typedef struct {
    int8_t osc, n;
    float  det, sub, fc, env, fd, fs, q, a, d, s, r, gain, lfo, lfohz, fmr, fmi, fmd, wide, pw;
} patch;

#ifdef MG_SMALL
#define SIDES 1 /* of the echo */
#else
#define SIDES 2
#endif
#define SN 1024
#define PER (1.0f / MG_RATE)

typedef struct {
    uint8_t  on, rel, stage, tr, kind, fl, npar, two; /* kind: 0 patch 1 preset 2 drum 3 measured 4 recorded 5 sung */
    const patch *p;
    const mg_va *va;
    const float *kt;
    float    k, kto, glide, age, lvl, rk, vel, amp, gl, gr, fe, pan;
    uint32_t end;
    int      qt;
    /* oscillators, filters: a drum and a patch use the same words their way */
    float    p1[5], p2[3], p3[3], pm[3], ps, sl[6];
    float    z1, z2, z3, z4, h, b[6];
    float    j, jt, jc, oe, am, cr, lp;
    float    f, r2, l1, l2, d1, d2, nl, nd, nlp, nhp, sw, sk;
    int      st;
    float    tune;
    int      hold;             /* blocks before it is heard: a measured sound needs as long to begin */
#ifdef MG_WIDE
    float    side[11];         /* filters of the right side */
#endif
    union {
        struct { float mc[18], ml[18], mk[18]; }; /* tones: phase, level, fall in a block */
        struct {
            mg_region g; float dr, fc;
            float   tl; int16_t lead;                 /* its level now: `lvl` is that of the noise, which is made ahead */
            int16_t r, old, wait;                     /* two readers: the second is on its way out */
            const int16_t *song;                      /* a sung note */
            const uint8_t *d[2]; int p[2], at, n; uint8_t ix[2]; float x, h[2][4], w[2][4]; /* a recording: where it is read, the last samples, dulled and as they were */
        } q;
    };
#ifdef MG_METER
    float    hz[2];
#endif
} voice;

typedef struct {
    mg_chan  c;
    float    g, gt, pan, exps, expt, mod, bend, cc74, cc74s, cc71, w, pk;
    float    lay, layt, layk, lays; /* its level while two pieces play */
    voice   *last;
    uint16_t turn;                  /* by key: which of two strokes comes next */
} chan;

struct mg_synth {
    /* the queue: the writer moves `wr`, the renderer `rd` */
    volatile uint32_t wr, rd;
    volatile uint32_t req, ack;
    volatile uint32_t frame;
    volatile int      active, maxv; uint32_t cut; /* voices taken for want of time */
    volatile float    fd, fdto, fdk, tone, master;
    mg_sev  *q;
    uint32_t qmask;
    mg_chan  nch[MG_DECK]; int nn, ndeck; mg_room nroom; /* ndeck -1: silence first */
    const mg_inst *bank; mg_live *live; const mg_sung *sung; int songs, unsung;

    chan     ch[MAXC]; int n;
    mg_room  room, r0, r1;
    float    rx, rk; int rt;         /* on its way from r0 to r1 */
    int      level, nv, uni, wide; /* wide: measured sounds have two sides */
    uint32_t rnd;
    float    duck, env, gain, lpl, lpr, tnl, tnr, mk, dc;
    int      duckhit;
    /* echo and room, half rate */
    int16_t *dl, *dr; int dcap, dlen, dto, dp; float eg;
    float    la, lb, ha, hb, dk;
    int16_t *rb[8]; int rcap[8], rlen[8], rp[8], rcapt;
    float    rg[8], rlp[8], damp, hpl, hpr, ph;
    int16_t *pre; int precap, prel, pp;
    float    ap[6][106]; int app[6];
    float    ola, ora;               /* last wet frame, for the way back up */
    csample  cb[1024]; int cp; float cph;
    voice    v[MAXV];
    /* a second thread may take voices: the list of a block, and whose turn it is - how many << 16 | the next one */
    uint8_t  list[MAXV + 1];
    float    wrev[B], wdly[B];       /* what the last block sent to the room and to the echo */
    volatile uint32_t ticket, helped, busy; /* helped: voices the other one has finished */
    int      pair;                   /* there is such a thread; without one no atomic operation is made - they do not work in PSRAM */
    void    *hm;                     /* what it has mixed */
    float    sn[SN];                 /* a sine; here because this memory is the fast one */
};

static inline float rnd(mg_synth *s) /* -1 .. 1 */
{
    s->rnd = s->rnd * 1664525u + 1013904223u;
    return (float)(int32_t)s->rnd * 4.6566129e-10f;
}
static inline float rnd01(mg_synth *s) { return (rnd(s) + 1.0f) * .49999994f; }
static inline float minf(float a, float b) { return a < b ? a : b; }
static inline float maxf(float a, float b) { return a > b ? a : b; }

static inline float ratio(float semitones) { return mgf_exp2(semitones * (1.0f / 12)); }
#define FENCE() __sync_synchronize()
/* a held sound: how long one round of it lies over the next */
static inline int lap_of(const mg_region *g) { const int n = (g->z[0] | g->z[1] << 8) * 16; return g->loop == 2 ? 7700 : n >> 2 < 11000 ? n >> 2 : 11000; }

/* mg_note.c */
void mgi_hush(mg_synth *s, voice *v);
void mgi_room_move(mg_synth *s);
void mgi_take_piece(mg_synth *s);
int  mgi_round_of(mg_synth *s, const mg_region *g, int first, float rate, float weight);
void mgi_note_on(mg_synth *s, const mg_sev *e);

/* A phase as a whole number: a turn is 2^32 */
#define FIX(x) ((uint32_t)((x) * 4294967296.0f))
#define SINE(a) sn[(a) >> 22]

/* mg_synth.c: the loops */
float mgi_add_osc(const float *sn, float *o, float a0, float d0, float w, float g);
void mgi_tones(const float *sn, float *o, float **pa, const float *da, const float *ga, const float *gs);
void mgi_tone(const float *sn, float *o, float *pa, float da, float ga, float gs);
void mgi_ladder(float *o, float *z, float kh, float g, float K, float drv, float mg);
void mgi_hiss(mg_synth *s, float *o, float g);
void mgi_formant(float *o, const float *in, float *b, float w, float iq, float gain);
void mgi_fm_osc(const float *sn, float *o, float *pa, float *pm, float da, float dm, float fd, float t, float u);
/* mg_va.c */
void mgi_va_block(mg_synth *s, voice *v, float k, float cc, float *o);
#ifdef MG_WIDE
void mgi_va_wide(mg_synth *s, voice *v, float k, float cc, float *L, float *R);
#endif

#endif /* MG_SYNTH_I_H */
