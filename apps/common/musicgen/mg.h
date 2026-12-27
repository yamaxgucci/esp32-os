/*
 * MUSICGEN - the composer: a piece from a seed, handed out bar by bar.
 *
 * A port of the browser version's composer.  Everything it decides it decides
 * the way that one does - the same generator, the same strings hashed, the
 * same order of draws - so a seed means the same piece in both places, and
 * host/compare.mjs holds them to it note for note.  That is why the numbers
 * here are doubles and why some expressions look longer than they need to be:
 * the order of evaluation is part of the format.
 *
 * Nothing in here knows about ArgonOS or about sound.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MG_COMPOSER_H
#define MG_COMPOSER_H

#include <stddef.h>
#include <stdint.h>

#include "mg_math.h"

#define MG_BPB 4        /* every style here is in four */
/* events in a bar; the densest measured is 160 */
#ifdef MG_SMALL
#define MG_MAXEV 208
#define MG_MAXVO 24     /* voices the variation code tells apart in a bar */
#define MG_VOEV 48      /* notes of one such voice in a bar */
#else
#define MG_MAXEV 288
#define MG_MAXVO 32
#define MG_VOEV 72
#endif
#define MG_MAXTR 16
#define MG_MAXTH 52     /* notes of a theme */

/* ---- random numbers ----------------------------------------------------- */

typedef struct { uint32_t s; } mg_rng;

uint32_t mg_hash_s(uint32_t h, const char *s);
uint32_t mg_hash_i(uint32_t h, int32_t v); /* the decimal digits of v */
#define MG_HASH0 2166136261u
mg_rng  mg_rng_new(uint32_t seed);
double  mg_f(mg_rng *r);
double  mg_r(mg_rng *r, double a, double b);
int     mg_i(mg_rng *r, int a, int b);
int     mg_ch(mg_rng *r, double p);
double  mg_g(mg_rng *r);
int     mg_idx(mg_rng *r, int n);                       /* pick: an index  */
int     mg_w(mg_rng *r, const double *w, int n);        /* weighted index  */
void    mg_shuf(mg_rng *r, int8_t *a, int n);

static inline int mg_mod(int a, int n) { a %= n; return a < 0 ? a + n : a; }

/* ---- harmony ------------------------------------------------------------ */

enum { MG_LOCRIAN, MG_PHRYGIAN, MG_HIJAZ, MG_HARMONIC, MG_AEOLIAN, MG_DORIAN,
       MG_MIXOLYDIAN, MG_IONIAN, MG_LYDIAN };

typedef struct {
    int8_t root, bass, n, iv[5], pcs[5];
    char   sym[13];
} mg_chord;

typedef struct {
    int8_t   n, nc, ix[8]; /* bars, distinct entries, entry of each bar */
    mg_chord c[8];
} mg_prog;

typedef struct { int8_t n, d[10]; } mg_scale;

void     mg_parse_prog(mg_prog *p, const char *s);
mg_scale mg_scale_for(int mode, const mg_chord *c);
int      mg_in_mode(int mode, int p); /* 0..11 above the tonic */
int      mg_deg_semi(const mg_scale *s, int d, int n); /* n: degrees used */
int      mg_nearest(int p, const int8_t *pcs, int n, int bias);
int      mg_has(const int8_t *a, int n, int v);
/* closest arrangement to `v` (n notes, -1 = no previous); replaces it */
void     mg_voice_lead(int8_t *v, int *vn, const int8_t *pcs, int np, int lo,
                       int hi, int n);

/* ---- melody ------------------------------------------------------------- */

typedef struct {
    float   t, d;
    int8_t  deg, strong, chord, u;
    double  orn;
} mg_tnote;

typedef struct {
    int16_t  n;
    int8_t   key; /* name * 16 + pool, -1 = empty */
    int8_t   mode;
    uint32_t used;
    mg_tnote a[MG_MAXTH];
} mg_theme;

typedef struct { int8_t cells, range, center, tries; } mg_thcfg;

void mg_make_theme(mg_theme *t, uint32_t seed, const mg_thcfg *o, int mode,
                   const mg_prog *prog);

/* ---- events ------------------------------------------------------------- */

enum { MG_NOTE, MG_CC, MG_PB };
enum { MG_SLIDE = 1, MG_ACC = 2, MG_TH = 4, MG_HIDE = 8 /* not heard yet: a part that is coming in */ };

#ifdef MG_SMALL /* a machine with less than 200 KB in all: one piece at a time, short lists */
typedef float mg_real;
#else
typedef double mg_real;
#endif
typedef struct {
    mg_real t, d;   /* quarters from the start of the bar */
    mg_real g;      /* where it was written, before swing and hands */
    mg_real a;      /* strength as written; the value for MG_CC and MG_PB */
    float   gl;     /* time of a slide, seconds */
    int16_t p, v;   /* pitch and velocity; the controller for MG_CC */
    uint8_t type, tr, fl, va;
} mg_ev;

typedef struct {
    mg_ev   *pool;
    uint16_t npool, n;
    uint16_t ix[MG_MAXEV];
} mg_list;

/* ---- styles ------------------------------------------------------------- */

/* what a part is to the music: decides when it hands over (mg_bridge.c) */
enum { MGR_PAD, MGR_PAD2, MGR_BASS, MGR_ARP, MGR_LEAD, MGR_AIR, MGR_KIT, MGR_FX };

typedef struct {
    const char *id;            /* as the browser version spells it: hashed */
    const char *ru, *en;
    int16_t syn;               /* MGS_... or MGV_... of mg_synth.h */
    float   vol, pan, rev, dly, cho, duck, cut, atk; /* atk: a measured sound begins no faster, s */
    float   env, decay;        /* the 303's knobs */
    float   human;             /* < 0: the piece's own */
    int16_t lo, hi, tune;
    uint8_t drum, tight, mono, role;
    int16_t alt;               /* a rendered sound's stand-in until it is ready: */
    float   altvol; int16_t alttune;
} mg_track;

enum { MGK_NONE, MGK_INTRO, MGK_BREATH, MGK_BREAK, MGK_BUILD, MGK_DROP,
       MGK_CH, MGK_SOLO };
enum { MGE_CONST, MGE_LIN, MGE_ARCH };

typedef struct {
    const char *ru, *en;
    char    h;
    uint8_t bars, ek, k;
    double  ea, eb;
} mg_section;

typedef struct { double max; int8_t calm, tense, pool; } mg_mood;
enum { MGPL_DARK, MGPL_MINOR, MGPL_MID, MGPL_LIGHT };

typedef struct {
    double size, decay, damp, pre;       /* reverb */
    double beats, fb, dlp;               /* delay */
    double lp, drive, duck, gain;
} mg_fx;

typedef struct mg_comp mg_comp;

typedef struct {
    const char *id, *ru, *en;
    const char *subs[7];          /* ids, NULL-terminated when shorter */
    const char *subs_ru[7], *subs_en[7];
    uint8_t nsub;
    double  intensity, valence, tension;
    const mg_mood *moods;
    uint8_t nmoods;
    const char *const *progs[4];
    uint8_t nprogs[4];
    const mg_section *form;       /* [0] is the introduction, the rest loops */
    uint8_t nform;
    mg_thcfg th;
    void (*make)(mg_comp *c, mg_rng *R);
    void (*bar)(mg_comp *c);
} mg_style;

#define MG_NSTYLES 5
#define MG_LOFI 4
extern const mg_style mg_styles[MG_NSTYLES];

/* ---- the piece ---------------------------------------------------------- */

typedef struct { int n, o, v; double t; } mg_loop;
typedef struct { double t, d; int g; } mg_fig;
typedef struct { int8_t d, s, on, acc, slide; double pr; } mg_acid;

/* what one bar hands to the next; copied whole to try a bar and take it back */
typedef struct {
    int8_t   vln[8], vl[8][5];
    int8_t   thmode[3][4];
    int8_t   haspv, hasvp, vps, boomgap;
    int16_t  pv;
    int8_t   vpv[3];
    int8_t   nvph, nfigh, nosth;
    uint32_t vph[2], figh[4], osth[2];
    int32_t  figsec, boomat;      /* INT32_MIN: not yet */
    double   canat, cangap;       /* < 0: not yet */
} mg_mem;

/* what the variation code remembers about one voice */
typedef struct {
    uint16_t key;
    uint8_t  used, st, hn, was, op;
    int16_t  run, lim;
    uint32_t h[18];
    double   on; uint8_t hason;
    uint8_t  ckn, ckop; int16_t ckrun, cklim; double ck[6];
} mg_vst;

typedef struct {
    int n;
    struct { uint16_t key; uint8_t n, dead; uint16_t id[MG_VOEV]; } v[MG_MAXVO];
} mg_voices;

/* harmony given from outside: a chord or two for the bar */
typedef struct {
    mg_chord ch[2], next;
    int      n, hasnext, key, mode, i; /* i: which bar of this chord */
} mg_harm;

typedef struct {
    double intensity, valence, tension, arc, tempo;
    int    soft;
} mg_params;

struct mg_comp {
    const mg_style *style;
    int      isub;
    const char *sub;
    char     seed[24];
    uint8_t  opt_free, opt_vary, opt_thin;
    uint8_t  opt_real;   /* set after mg_comp_init: the rendered sounds of mg_bank */
    uint8_t  warm;       /* the next bar follows a crossing */
    const struct mg_sing *sing; /* or NULL: who sings the part `singer`, and the syllables just had (mg_sing.h) */
    uint8_t  singer, nsung, sung[3];
    uint32_t hs, hv, h0; /* hash of the seed; of "seed|style|sub"; with a "|" */

    int32_t  bar, sec, sb;
    int32_t  pos, sbt;   /* bars played on given chords; the bar a theme is at */
    double   bpmnow;

    /* the piece */
    int      key, ntr;
    double   bpm, swing, swinggrid, human, push;
    int      free;
    mg_fx    fx;
    mg_track tr[MG_MAXTR];
    union {
        struct {
            mg_loop breath, whale, metal, metal2, bowl, radio, str;
            struct { uint8_t key; int8_t s; double v, th; } kit[12];
            int     nkit;
            const char *tick; int tickkey;
            const int8_t *voice; int8_t col[2];
            mg_fig  fig[3][5]; int nfig[3];
            const int8_t *ost; const double *ostr; int nostr;
        } w;
        struct {
            mg_acid lines[6][16];
            const char *oh, *perc;
            const double *stab; int nstab;
            double  fase;
        } a;
        struct { const char *bass; int8_t arp[16]; } s;
        struct { struct { double len, at, th; int deg; } loops[5];
                 int8_t seq[8], seq2[6]; } sp;
        struct { const char *k; const double (*comp)[2]; int ncomp; } l;
    } u;

    mg_mem   mem, mem0, mem1;
    mg_theme themes[3];
    mg_prog  progs[3]; int8_t progkey[3]; uint32_t tick;

    /* the bar being written */
    double   e, val, ten, qps;
    int      mode, pool, hold, first, lastbar, fresh, inth;
    const mg_section *csec, *nsec;
    const mg_prog *pr;
    const mg_chord *chord, *nchord;
    mg_chord ch[2]; int nch;  /* the chords of the bar: nearly always one */
    int      keyout;          /* the key it was written in */
    mg_section hsec;
    mg_chord lastch; int lastkey, lastmode;
    mg_scale sc;
    mg_rng   hr;
    mg_list *out, ev, alt;

    /* variation, thinning, entrances */
    mg_vst   vst[40];
    uint32_t seen[64]; int nseen; /* figures the theme has had */
    mg_voices va, vb;
    uint16_t thinned[24]; int nthinned;
    uint8_t  quiet[MG_MAXTR]; double grow[MG_MAXTR];

    /* the result: ev in time order, and */
    double   bpm_out;
    int32_t  bar_out, sec_out;
    const mg_section *sec_ptr;
};

/* events live in two pools of MG_MAXEV the caller provides */
void mg_comp_init(mg_comp *c, int style, int sub, const char *seed, int free_hits,
                  mg_ev *pool_a, mg_ev *pool_b);
/* compose the next bar into c->ev (use mg_at) */
void mg_next(mg_comp *c, const mg_params *p);
/* the same at a given tempo and, unless H is NULL, on given chords */
void mg_next_in(mg_comp *c, const mg_params *p, double bpm, const mg_harm *H);
double mg_aim(const mg_comp *c, const mg_params *p); /* the tempo it is heading for */
int  mg_mode_of(const mg_comp *c, const mg_params *p);
const mg_chord *mg_chord_at(const mg_comp *c, double t);
static inline const mg_ev *mg_at(const mg_comp *c, int i)
{
    return &c->ev.pool[c->ev.ix[i]];
}

/* ---- what the styles write with ----------------------------------------- */

mg_rng mg_R(const mg_comp *c, const char *n);
mg_rng mg_Ri(const mg_comp *c, const char *n, int i);
double mg_swing(const mg_comp *c, double t);
mg_ev *mg_n(mg_comp *c, int tr, double t, double d, double p, double v);
void   mg_cc(mg_comp *c, int tr, double t, int cc, double v);
void   mg_pb(mg_comp *c, int tr, double t, double v);
typedef double (*mg_shape)(double);
void   mg_ramp(mg_comp *c, int tr, int cc, double t0, double t1, double a,
               double b, int n, mg_shape f);
void   mg_bend(mg_comp *c, int tr, double t, double from, double dur);
double mg_lv(const mg_comp *c, double th, double w);
int    mg_on(const mg_comp *c, const char *name, double p);
int    mg_vl(mg_comp *c, int slot, const int8_t *pcs, int np, int lo, int hi,
             int n, int8_t *out);
void   mg_pat(mg_comp *c, int tr, int key, const char *s, double vel);
int    mg_deg(const mg_comp *c, int d);
int    mg_pcs(const mg_comp *c, int8_t *out); /* the chord, in this key */
typedef struct { double t, d, orn; int p, strong; } mg_pnote;
/* the theme of this section, its notes in this bar, realised */
int    mg_play(mg_comp *c, int tonic, mg_pnote *out);

/* mg_vary.c */
uint16_t mg_vkey(const mg_comp *c, const mg_ev *e);
void   mg_voices_of(const mg_comp *c, const mg_list *l, mg_voices *v);
void   mg_vary_bar(mg_comp *c);
void   mg_thin(mg_comp *c, double e, int drop, double jump);
int    mg_list_add(mg_list *l, const mg_ev *e); /* pool index or -1 */
void   mg_list_del(mg_list *l, int id);

/* Called now and then while a piece or a bar is being written, which takes up
 * to a quarter of a second: for a program that has something more urgent to run
 * on the same core.  NULL: nothing. */
extern void (*mg_breath)(void);
#define MG_BREATH() do { if (mg_breath) mg_breath(); } while (0)

#endif /* MG_COMPOSER_H */
