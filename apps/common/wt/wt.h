/*
 * wt - a wavetable synthesizer: the sound of MORPH (apps/morph).
 *
 *   two oscillators over wavetables, each up to seven voices wide, bent, synced
 *   or modulated by one another; a sub, a noise that may be a recording; two
 *   filters; three envelopes, four drawn LFOs, four macros, sixteen lines of
 *   matrix; and effects.
 *
 * It knows nothing of the system: memory comes from the caller, sound goes
 * into his buffer.  One thread calls wt_render and wt_note and friends.  A
 * patch (`wt.p`) may be written by another at any time: every number in it is
 * looked at once a block and held to its limits there.
 *
 * A block is 64 frames.  Everything that moves is worked out once a block and
 * led in a straight line through it.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef WT_H
#define WT_H

#include <stdint.h>

#include "wt_table.h"

/* WT_SMALL is the build for a chip without external memory (the CYD): shorter
 * tables and lines, fewer voices, and one side only - it has one speaker. */
#define WT_B 64
#define WT_NOTES 16          /* what a patch may ask for */
#ifdef WT_SMALL
#define WT_POLY 6            /* what there is */
#define WT_VOICES (WT_POLY + 2)
#define WT_SIDES 1
#define WT_COMBS 4           /* lines for the filters that need one, shared by all voices */
#define WT_LINE 512
#define WT_SLABS 1           /* the tables are in fast memory already */
#else
#define WT_POLY 16
#define WT_VOICES (WT_POLY + 4) /* some on their way out */
#define WT_SIDES 2
#define WT_LINE 1024
#define WT_SLABS 24
#endif
#define WT_UNI 7
#define WT_SLOTS 16
#define WT_SHAPE 32

/* ---- the numbers of a patch ---------------------------------------------- */

/* how a number is shown and what it means */
enum {
    WK_PCT,     /* 0..1000: 0..100 % */
    WK_BI,      /* -1000..1000: -100..100 % */
    WK_INT, WK_ONOFF, WK_ENUM,
    WK_CENT,    /* -100..100 */
    WK_TIME,    /* 0..1000: 0 .. 10 s, the cube of it */
    WK_FREQ,    /* 0..1000: 20 Hz .. 20 kHz, ten octaves */
    WK_RATE,    /* 0..1000: .02 .. 40 Hz, eleven octaves */
    WK_DB,      /* -240..240: tenths of a decibel */
    WK_NOTE     /* a key */
};
#define WT_OSC(X, N, S) \
    X(N##_ON, S ".on", WK_ONOFF, 0, 1, 0, 0) \
    X(N##_LEVEL, S ".level", WK_PCT, 0, 1000, 750, 1) \
    X(N##_PAN, S ".pan", WK_BI, -1000, 1000, 0, 1) \
    X(N##_ROUTE, S ".route", WK_ENUM, 0, 3, 0, 0) \
    X(N##_OCT, S ".oct", WK_INT, -4, 4, 0, 0) \
    X(N##_SEMI, S ".semi", WK_INT, -12, 12, 0, 100) \
    X(N##_FINE, S ".fine", WK_CENT, -100, 100, 0, 100) \
    X(N##_POS, S ".pos", WK_PCT, 0, 1000, 0, 1) \
    X(N##_UNI, S ".uni", WK_INT, 1, WT_UNI, 1, 0) \
    X(N##_DET, S ".det", WK_PCT, 0, 1000, 250, 1) \
    X(N##_BLEND, S ".blend", WK_PCT, 0, 1000, 500, 1) \
    X(N##_WIDTH, S ".width", WK_PCT, 0, 1000, 1000, 1) \
    X(N##_PHASE, S ".phase", WK_PCT, 0, 1000, 0, 1) \
    X(N##_RAND, S ".rand", WK_PCT, 0, 1000, 1000, 0) \
    X(N##_WARP, S ".warp", WK_ENUM, 0, WT_NWARP - 1, 0, 0) \
    X(N##_AMT, S ".amt", WK_PCT, 0, 1000, 0, 1)
#define WT_FILT(X, N, S, ON) \
    X(N##_ON, S ".on", WK_ONOFF, 0, 1, ON, 0) \
    X(N##_TYPE, S ".type", WK_ENUM, 0, WT_NFILT - 1, 1, 0) \
    X(N##_CUT, S ".cut", WK_FREQ, 0, 1000, 700, 1) \
    X(N##_RES, S ".res", WK_PCT, 0, 1000, 150, 1) \
    X(N##_DRIVE, S ".drive", WK_PCT, 0, 1000, 0, 1) \
    X(N##_KEY, S ".key", WK_PCT, 0, 1000, 0, 1) \
    X(N##_MIX, S ".mix", WK_PCT, 0, 1000, 1000, 1)
#define WT_ENVL(X, N, S) \
    X(N##_DLY, S ".delay", WK_TIME, 0, 1000, 0, 0) \
    X(N##_ATT, S ".att", WK_TIME, 0, 1000, 50, 1) \
    X(N##_HOLD, S ".hold", WK_TIME, 0, 1000, 0, 0) \
    X(N##_DEC, S ".dec", WK_TIME, 0, 1000, 460, 1) \
    X(N##_SUS, S ".sus", WK_PCT, 0, 1000, 700, 1) \
    X(N##_REL, S ".rel", WK_TIME, 0, 1000, 270, 1)
#define WT_LFOL(X, N, S) \
    X(N##_RATE, S ".rate", WK_RATE, 0, 1000, 600, 1) \
    X(N##_SYNC, S ".sync", WK_ONOFF, 0, 1, 0, 0) \
    X(N##_DIV, S ".div", WK_ENUM, 0, WT_NDIV - 1, 7, 0) \
    X(N##_MODE, S ".mode", WK_ENUM, 0, 2, 1, 0) \
    X(N##_RISE, S ".rise", WK_TIME, 0, 1000, 0, 0) \
    X(N##_PHASE, S ".phase", WK_PCT, 0, 1000, 0, 0)
/*  name, key in a file, kind, least, most, as it is at first, and how much of
 *  its own unit a full line of the matrix adds (0: it cannot be a target;
 *  for the kinds of 0..1000, 1 is the whole way) */
#define WT_PARAMS(X) \
    WT_OSC(X, A, "a") WT_OSC(X, B, "b") \
    X(SUB_ON, "s.on", WK_ONOFF, 0, 1, 0, 0) \
    X(SUB_SHAPE, "s.shape", WK_ENUM, 0, 3, 0, 0) \
    X(SUB_OCT, "s.oct", WK_INT, -3, 1, -1, 0) \
    X(SUB_LEVEL, "s.level", WK_PCT, 0, 1000, 600, 1) \
    X(SUB_ROUTE, "s.route", WK_ENUM, 0, 3, 0, 0) \
    X(NOI_ON, "n.on", WK_ONOFF, 0, 1, 0, 0) \
    X(NOI_TYPE, "n.type", WK_ENUM, 0, WT_NNOISE - 1, 0, 0) \
    X(NOI_LEVEL, "n.level", WK_PCT, 0, 1000, 400, 1) \
    X(NOI_PAN, "n.pan", WK_BI, -1000, 1000, 0, 1) \
    X(NOI_ROUTE, "n.route", WK_ENUM, 0, 3, 0, 0) \
    X(NOI_PITCH, "n.pitch", WK_INT, -36, 36, 0, 100) \
    X(NOI_KEY, "n.key", WK_ONOFF, 0, 1, 1, 0) \
    X(NOI_LOOP, "n.loop", WK_ONOFF, 0, 1, 0, 0) \
    X(NOI_START, "n.start", WK_PCT, 0, 1000, 0, 1) \
    X(NOI_ROOT, "n.root", WK_NOTE, 0, 127, 60, 0) \
    WT_FILT(X, F1, "f1", 1) WT_FILT(X, F2, "f2", 0) \
    X(PARALLEL, "f.par", WK_ONOFF, 0, 1, 0, 0) \
    WT_ENVL(X, E1, "e1") WT_ENVL(X, E2, "e2") WT_ENVL(X, E3, "e3") \
    WT_LFOL(X, L1, "l1") WT_LFOL(X, L2, "l2") WT_LFOL(X, L3, "l3") WT_LFOL(X, L4, "l4") \
    X(M1, "m1", WK_PCT, 0, 1000, 0, 0) X(M2, "m2", WK_PCT, 0, 1000, 0, 0) \
    X(M3, "m3", WK_PCT, 0, 1000, 0, 0) X(M4, "m4", WK_PCT, 0, 1000, 0, 0) \
    X(VOL, "vol", WK_PCT, 0, 1000, 700, 1) \
    X(PAN, "pan", WK_BI, -1000, 1000, 0, 1) \
    X(PITCH, "pitch", WK_INT, -24, 24, 0, 100) \
    X(POLY, "poly", WK_INT, 1, WT_NOTES, 8, 0) \
    X(MODE, "mode", WK_ENUM, 0, 2, 0, 0) \
    X(GLIDE, "glide", WK_TIME, 0, 1000, 0, 1) \
    X(BEND, "bend", WK_INT, 0, 24, 2, 0) \
    X(VEL, "vel", WK_PCT, 0, 1000, 500, 0) \
    X(TEMPO, "tempo", WK_INT, 40, 240, 120, 0) \
    X(D_ON, "d.on", WK_ONOFF, 0, 1, 0, 0) \
    X(D_TYPE, "d.type", WK_ENUM, 0, 4, 0, 0) \
    X(D_DRIVE, "d.drive", WK_PCT, 0, 1000, 300, 1) \
    X(D_TONE, "d.tone", WK_PCT, 0, 1000, 800, 1) \
    X(D_MIX, "d.mix", WK_PCT, 0, 1000, 1000, 1) \
    X(C_ON, "c.on", WK_ONOFF, 0, 1, 0, 0) \
    X(C_RATE, "c.rate", WK_RATE, 0, 1000, 460, 1) \
    X(C_DEPTH, "c.depth", WK_PCT, 0, 1000, 400, 1) \
    X(C_DELAY, "c.delay", WK_PCT, 0, 1000, 400, 1) \
    X(C_FB, "c.fb", WK_BI, -1000, 1000, 0, 1) \
    X(C_MIX, "c.mix", WK_PCT, 0, 1000, 500, 1) \
    X(H_ON, "h.on", WK_ONOFF, 0, 1, 0, 0) \
    X(H_RATE, "h.rate", WK_RATE, 0, 1000, 330, 1) \
    X(H_DEPTH, "h.depth", WK_PCT, 0, 1000, 600, 1) \
    X(H_FREQ, "h.freq", WK_FREQ, 0, 1000, 500, 1) \
    X(H_FB, "h.fb", WK_BI, -1000, 1000, 500, 1) \
    X(H_MIX, "h.mix", WK_PCT, 0, 1000, 500, 1) \
    X(Q_ON, "q.on", WK_ONOFF, 0, 1, 0, 0) \
    X(Q_LOF, "q.lof", WK_FREQ, 0, 1000, 330, 1) \
    X(Q_LOG, "q.log", WK_DB, -240, 240, 0, 240) \
    X(Q_HIF, "q.hif", WK_FREQ, 0, 1000, 750, 1) \
    X(Q_HIG, "q.hig", WK_DB, -240, 240, 0, 240) \
    X(Y_ON, "y.on", WK_ONOFF, 0, 1, 0, 0) \
    X(Y_SYNC, "y.sync", WK_ONOFF, 0, 1, 1, 0) \
    X(Y_DIV, "y.div", WK_ENUM, 0, WT_NDIV - 1, 9, 0) \
    X(Y_TIME, "y.time", WK_TIME, 0, 500, 320, 0) \
    X(Y_FB, "y.fb", WK_PCT, 0, 1000, 400, 1) \
    X(Y_WIDE, "y.wide", WK_PCT, 0, 1000, 1000, 1) \
    X(Y_TONE, "y.tone", WK_PCT, 0, 1000, 600, 1) \
    X(Y_MIX, "y.mix", WK_PCT, 0, 1000, 250, 1) \
    X(R_ON, "r.on", WK_ONOFF, 0, 1, 0, 0) \
    X(R_SIZE, "r.size", WK_PCT, 0, 1000, 600, 0) \
    X(R_DECAY, "r.decay", WK_PCT, 0, 1000, 500, 1) \
    X(R_DAMP, "r.damp", WK_PCT, 0, 1000, 500, 1) \
    X(R_PRE, "r.pre", WK_PCT, 0, 1000, 100, 0) \
    X(R_MIX, "r.mix", WK_PCT, 0, 1000, 250, 1) \
    X(K_ON, "k.on", WK_ONOFF, 0, 1, 0, 0) \
    X(K_AMT, "k.amt", WK_PCT, 0, 1000, 500, 1)

enum { WW_OFF, WW_SYNC, WW_SOFT, WW_BENDP, WW_BENDM, WW_PWM, WW_MIRROR, WW_FM, WW_FMSUB, WW_AM, WW_RM, WT_NWARP };
enum { WF_LP12, WF_LP24, WF_BP12, WF_BP24, WF_HP12, WF_HP24, WF_NOTCH, WF_PEAK, WF_LADDER, WF_COMBP, WF_COMBM, WF_PHASER, WF_VOWEL, WT_NFILT };
enum { WN_WHITE, WN_PINK, WN_BROWN, WN_DUST, WN_STEP, WN_SAMPLE, WT_NNOISE };
enum { WR_F1, WR_F2, WR_BOTH, WR_DRY };
enum { WD_SOFT, WD_HARD, WD_TUBE, WD_FOLD, WD_CRUSH };
#define WT_NDIV 16

#define X(n, k, kind, a, b, d, m) WP_##n,
enum { WT_PARAMS(X) WT_NP };
#undef X
typedef struct { char key[9]; int16_t least, most, first, full; uint8_t kind; } wt_param;
extern const wt_param wt_params[WT_NP];
extern const float    wt_div_beats[WT_NDIV];
extern const char     wt_div_name[WT_NDIV][6];
#define WT_OSCP (WP_B_ON - WP_A_ON)     /* from a number of A to that of B */
#define WT_FILTP (WP_F2_ON - WP_F1_ON)
#define WT_ENVP (WP_E2_DLY - WP_E1_DLY)
#define WT_LFOP (WP_L2_RATE - WP_L1_RATE)
int wt_param_by_key(const char *key, int n); /* -1: none */
float wt_time_s(int v);                      /* what WK_TIME, WK_FREQ, WK_RATE mean */
float wt_freq_hz(int v);
float wt_rate_hz(int v);

/* ---- the matrix ---------------------------------------------------------- */

enum { WS_NONE, WS_ENV1, WS_ENV2, WS_ENV3, WS_LFO1, WS_LFO2, WS_LFO3, WS_LFO4, WS_VEL, WS_NOTE, WS_WHEEL, WS_BEND, WS_TOUCH, WS_RND, WS_M1, WS_M2, WS_M3, WS_M4, WS_ALT, WT_NSRC };
extern const char wt_src_key[WT_NSRC][6];
#define WT_BIPOLAR 1u
typedef struct { uint8_t src, dst, via, flags; int8_t depth; } wt_slot; /* depth -100..100; dst a WP_ */

typedef struct { uint8_t y[WT_SHAPE], steps; } wt_shape; /* 0..255; steps 1: held, 0: led from one to the next */

typedef struct {
    int16_t  v[WT_NP];
    wt_slot  slot[WT_SLOTS];
    wt_shape shape[4];
} wt_patch;
void wt_patch_init(wt_patch *p);                 /* one saw through a filter */
void wt_shape_set(wt_shape *s, int which);       /* 0 sine 1 triangle 2 saw up 3 saw down 4 square 5 random steps */

/* ---- sound --------------------------------------------------------------- */

typedef struct { const int16_t *d; uint32_t frames; float rate; } wt_sample;

#define WT_PAGE 1028         /* bytes: 512 points and the one after them, even */
#define WT_SLAB (4 * WT_PAGE)
/* Frames that sound now, copied into fast memory */
typedef struct {
    uint8_t *mem;
    int      slabs;
    struct { uint8_t cls; uint32_t used[4]; int16_t who[4]; } s[WT_SLABS]; /* cls: 1, 2 or 4 parts */
    uint8_t  where[2 * WT_FRAMES * WT_LEVELS];  /* which part holds it, +1; 0 none */
    uint32_t tick, hits, copies, misses;
} wt_cache;

typedef struct { float v; uint8_t st; float t; } wt_env;
#ifdef WT_SMALL
typedef volatile uint32_t wt_line; /* two points in each, 1.0 is 2048; touched as a whole only, see wt_slow_size() */
#else
typedef float wt_line;
#endif
typedef struct { float s[2][8], c[12], drv, mix; int8_t type; uint8_t used; uint16_t at; wt_line *line[2]; } wt_filter; /* type -1: begin anew */
typedef struct {
    uint32_t ph[WT_UNI];
    float    pos, amt, g[6];                    /* as they were at the end of the last block */
    int8_t   lv; uint8_t fresh;
    int8_t   thin;      /* how many of its unison sound */
} wt_oscs;
typedef struct {
    volatile uint8_t st; /* 0 silent, 1 held, 2 let go, 3 taken away: gone in two blocks */
    uint8_t  key, stereo, lane, fresh;
    uint32_t born;
    float    vel, rnd, alt, note, aim, slide, amp, fade, gl, gr;
    wt_env   env[3];
    float    lfo[4], age;
    wt_oscs  o[2];
    uint32_t subp; float subl; int8_t sublv;
    float    nz[4], nl; uint32_t npos, nfrac, rng;
    wt_filter f[2];
    float    hold[WT_B], ng[2];
    float    m[WT_NP];  /* what the matrix adds, in the number's own unit */
} wt_voice;

typedef struct wt_fx wt_fx;
/* What one core needs to render voices: see wt_help */
typedef struct {
    wt_cache cache;
    float    dry[2][WT_B];
    float    w[17][WT_B]; uint32_t q[WT_B];     /* what a voice, then an effect, works in: 5 KB are not asked of a stack */
} wt_lane;

typedef struct wt {
    /* the caller's to set */
    wt_patch  p;
    const wt_table *volatile table[2];  /* changed between blocks: see wt_tables_seen */
    wt_sample       sample;
    volatile float  wheel, bend, touch; /* 0..1, -1..1, 0..1 */
    int             limit;              /* no more voices than this, whatever the patch says */
    /* to look at */
    float           lfo_now[4], env_now[3], cut_now[2], pos_now[2], peak[2];
    int             sounding;
    uint32_t        blocks;
    /* its own */
    float           rate, per, lim;
    float           base[WT_NP];
#ifndef WT_SMALL
    int16_t         still[WT_NP];       /* the knobs `base` has come to rest at */
    int             moving;
    float           rstep[128], rhold;  /* the room: what a step of its lines was worth in each block that is still in them */
#endif
#ifdef WT_SMALL
    wt_line        *combs[WT_COMBS];
#else
    wt_table        basic;              /* sine, triangle, saw, square */
#endif
    uint32_t        seq, rng;
    float           clock[4];           /* LFOs that run by themselves */
    wt_voice        v[WT_VOICES];
    int             last;               /* the voice whose sources move the effects */
    uint8_t         held[24]; int nheld, pedal; uint8_t vels[24]; uint8_t kept[16];
    float           gm[WT_NP];
    const wt_table *seen[2];
    uint32_t        dsts;               /* the targets of the matrix, to see that they changed */
    wt_lane         lane[2];
    int             thin;               /* the caller's to set: so many saws of a unison at most, from the outermost inwards */
    int             lanes;
    volatile uint32_t job, done;
#ifndef WT_SMALL
    float           before[2][WT_B];     /* two cores: the voices of the block before, for the effects */
    int             lean;               /* two cores: what the effects weigh, in sixteenths of a voice */
    float           voice_t;            /* and how long a voice takes, where there is a clock to ask */
    uint32_t        lane_t[2];
#endif
    void          (*call)(void *); void *callarg;
    void          (*rest)(void);      /* the caller's to set, may be 0: give the core away for a moment */
    float           bus[2][WT_B], late[2][WT_B], lgain, lpeak, vol, nothing[WT_B];
    wt_fx          *fx;
} wt;

/* `s` wants fast memory, `slow` may be the external kind; either is zeroed here */
#ifdef WT_SMALL
/* In pieces, for there the memory is in pieces: 0, the room,
 * and 1, the combs, are touched in whole words only and may be of the kind that
 * is for code; 2 is the echo; 3 the rest. */
#define WT_SLOWS 4
#define WT_WORDS 2
uint32_t wt_slow_size(int piece);
void wt_init(wt *s, void *const slow[WT_SLOWS], uint32_t rate);
/* The line of the echo, 16 KB, as a place to work in: the echo dies away in
 * 20 ms, then it is lent.  Give it back with 0. */
void  wt_borrow(wt *s, int on);
void *wt_borrowed(const wt *s); /* 0: not yet */
#else
uint32_t wt_slow_size(void);
void wt_init(wt *s, void *slow, uint32_t rate);
#endif
void wt_cache_give(wt *s, int lane, void *mem, uint32_t bytes); /* 8 KB .. 96 KB of fast memory; none is allowed */

/* A second core: `call` is to wake a thread there that then calls wt_help once.
 * It takes about half of the voices of every block. */
void wt_pair(wt *s, void (*call)(void *), void *arg); /* call 0: alone again */
void wt_help(wt *s);

void wt_note_on(wt *s, int key, int vel);        /* vel 0 is off */
void wt_note_off(wt *s, int key);
void wt_pedal(wt *s, int down);
void wt_quiet(wt *s, int now);                   /* all keys up; `now`: and no tails */
void wt_render(wt *s, int16_t *out, int frames); /* stereo; frames a multiple of 64 */
/* 1 once nothing reads a table that was in table[] before: it may be freed */
int  wt_tables_seen(const wt *s);
float wt_shape_at(const wt_shape *s, float x);   /* 0..1 */
/* how loud a filter leaves a frequency, for drawing it */
float wt_filter_gain(int type, float cut_hz, float res, float hz, float rate);

/* ---- a patch as text ----------------------------------------------------- */

typedef struct { uint8_t kind; int16_t size; char text[120]; } wt_source; /* where a table is from */
enum { WTS_WAVE, WTS_PARTIALS, WTS_WAV };        /* a formula of x, of n, a file */
typedef struct { char name[32]; wt_source osc[2]; char sample[120]; wt_patch p; } wt_preset;
void wt_preset_init(wt_preset *t);
int  wt_preset_read(wt_preset *t, const char *text, int n);  /* 1: it was one */
int  wt_preset_write(const wt_preset *t, char *to, int most); /* the length, 0 if there was no room */

#endif /* WT_H */
