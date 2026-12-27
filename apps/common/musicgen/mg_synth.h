/*
 * MUSICGEN - the instrument: some thirty voices of virtual analogue, drums
 * and a room, in single precision at 22 050 Hz.
 *
 * The composer's side talks to it through a queue of events stamped with the
 * frame they are due at; one thread writes, one renders, nothing is locked.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MG_SYNTH_H
#define MG_SYNTH_H

#include <stddef.h>
#include <stdint.h>

#include "mg_presets.h"

struct mg_live;
#define MG_RATE 22050
#define MG_BLOCK 64      /* one step of envelopes and filters: 2.9 ms */

/* small patches, drum kits, and from MGV_FIRST the fitted presets */
enum {
    MGS_ACIDSAW, MGS_ACIDSQ, MGS_ANABASS, MGS_SUPERSAW, MGS_PLUCK, MGS_LEAD, MGS_SUBB, MGS_DRONE,
    MGS_WIND, MGS_CRACKLE, MGS_WHALE, MGS_REVERSE, MGS_ORGAN, MGS_CRYSTAL, MGS_EPIANO, MGS_PIANO,
    MGS_VIBES, MGS_CHOIR, MGS_DIST, MGS_WARM, MGS_GLASSPAD, MGS_STRINGS, MGS_WHISTLE, MGS_FLUTE,
    MGS_SAX, MGS_TRUMPET, MGS_JGUITAR, MGS_NYLON, MGS_UPRIGHT, MGS_REVMETAL,
    MGS_SWELL, MGS_CHIPSWELL, MGS_CHIPLEAD, MGS_CHIPARP, MGS_CHIPCHORD, MGS_CHIPBELL, MGS_CHIPBASS, MGS_NPATCH,
    MGS_LOG = 40, MGS_BOOM, MGS_SKINS, MGS_KIT808, MGS_KITEL, MGS_KITSTD, MGS_KITBRUSH, MGS_KITCHIP,
    MGS_SING = 60 /* a voice (mg_sing.h) */,
    MGV_FIRST = 64, MGV_BEFORE_ = 63, MGV_LIST, MGV_END,
    MGB_FIRST = 256 /* a measured sound: 256 + its place in the table given to mg_synth_bank */
};

/* A measured sound (mg_bank.h), played by mg_live.h */
#define MG_REGIONS 14
typedef struct {
    const uint8_t *z, *nz;  /* the sound, its noise */
    float   root, shift, gain, a, r;
    uint8_t hard, wide;     /* only for a heavy hand; its two sides differ */
    uint8_t kl, kh, loop, full, ready, turn, still; /* still: its noise does not follow the key, as breath and bow do not; turn: 1 or 2, of two strokes on one key; ready: a plain recording of our own; loop: 1 goes round, 2 a background, every round from another place */
} mg_region;
typedef struct { const mg_region *r; int n, va, drum; /* va: they are variants, not a keyboard; drum: a key may have several */ } mg_inst;

/* A sung note, put together beforehand; an event's `gl` is its place in the table.  n 0: not ready */
#define MG_SUNG 48
typedef struct { const int16_t *d; int len; volatile int n; float gain; } mg_sung;

int   mg_va_note(int syn);
float mg_va_rev(int syn);
float mg_va_dly(int syn);

/* what the synthesizer needs to know about a track */
typedef struct {
    int16_t syn, tune, alt, alttune; /* alt: what to play when there is no such sound */
    float   altvol, vol, pan, rev, dly, cho, duck, cut, atk, env, decay;
    uint8_t drum, mono, mute;
} mg_chan;
typedef struct {
    float size, decay, damp, pre, dtime, fb, dlp, lp, drive, duck, gain;
} mg_room;

/*
 * One event; type as in mg.h, and for two pieces at once:
 *   MGE_CUT  the chord changes: `d` pitch classes that may go on (bits),
 *            `gl` parts it is about (bits), v | fl << 8 those let go gently
 *   MGE_LAY  a part's level goes from p/255 to v/255 in `d` frames; both 0 and
 *            `fl`: its notes end
 *   MGE_ROOM the room of the piece that joined last, reached in `d` frames
 * `tr` counts through both decks: the second one's parts start at MG_DECK.
 */
enum { MGE_CUT = 3, MGE_LAY, MGE_ROOM };
#define MG_DECK 16
#ifdef MG_SMALL
#define MG_DECKS 1 /* pieces at once */
#else
#define MG_DECKS 2
#endif
typedef struct {
    uint32_t f;      /* frame it is due at */
    float    d;      /* a note's length in frames; the value of a controller */
    float    gl;
    uint8_t  type, tr, p, v, fl, va;
} mg_sev;

typedef struct mg_synth mg_synth;

#define MG_QUEUE 1024 /* a power of two */

/* Bytes of the state proper (keep it in fast memory) and of the delay lines
 * and the queue.  `level` 0..2 trades voices, unison and room for memory. */
size_t mg_synth_size(int level, size_t *lines);
void   mg_synth_init(mg_synth *s, int level, void *lines);

/* the writer's side */
int      mg_synth_space(const mg_synth *s);
int      mg_synth_push(mg_synth *s, const mg_sev *e);
void     mg_synth_piece(mg_synth *s, const mg_chan *ch, int n, const mg_room *r); /* silence, then this */
void     mg_synth_join(mg_synth *s, int deck, const mg_chan *ch, int n, const mg_room *r); /* a second piece, silent until MGE_LAY */
void     mg_synth_bank(mg_synth *s, const mg_inst *table, struct mg_live *live); /* before the first render */
void     mg_synth_sung(mg_synth *s, const mg_sung *table); /* the same; MG_SUNG of them */
int      mg_synth_songs(const mg_synth *s, int *missed); /* notes sung, and those not ready or without room */
const float *mg_synth_sine(const mg_synth *s); /* 1024 of it, in fast memory */
int      mg_synth_taken(const mg_synth *s);   /* the last piece has been picked up */
void     mg_synth_mute(mg_synth *s, int ch, int on);
void     mg_synth_vol(mg_synth *s, int ch, float db);
void     mg_synth_fade(mg_synth *s, float to, float sec);
float    mg_synth_faded(const mg_synth *s);
void     mg_synth_treble(mg_synth *s, float db);
void     mg_synth_master(mg_synth *s, float db);
uint32_t mg_synth_cut(const mg_synth *s); /* voices it has silenced for it so far */
void     mg_synth_limit(mg_synth *s, int voices); /* when the chip is late */
uint32_t mg_synth_frame(const mg_synth *s);
int      mg_synth_active(const mg_synth *s);
float    mg_synth_peak(mg_synth *s, int ch);      /* since the last ask */

/*
 * For a chip with a second core: a thread of its own calls this whenever a
 * render begins, and it takes part until that render is over.  Nothing waits
 * for it to come: what it does not take, the renderer does itself.
 */
void     mg_synth_help(mg_synth *s);
void     mg_synth_pair(mg_synth *s); /* before the first render: there will be one, and the synthesizer is in internal memory */
/* the renderer's side: `n` a multiple of MG_BLOCK, stereo or mono frames */
void mg_synth_render(mg_synth *s, int16_t *out, int n, int channels);

#endif /* MG_SYNTH_H */
