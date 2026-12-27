/*
 * MUSICGEN - the composer and the instrument put together: what to play now,
 * where the mood is on its way to, and handing bars over in time.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MG_PLAYER_H
#define MG_PLAYER_H

#include "mg.h"
#include "mg_bank.h"
#include "mg_bridge.h"
#include "mg_sing.h"
#include "mg_synth.h"

typedef struct {
    int      style, sub, free_hits;
    uint32_t seed;
    float    intensity, valence, tension; /* where the listener wants it */
    int      arc, smooth;                 /* sections on; seconds end to end */
    float    tempo;
    int      real;                        /* the measured sounds, when there is a bank */
    int      voice;                       /* lo-fi: the melody is sung, when there is who can */
} mg_set;

#define MG_NVIEW 6
typedef struct { uint32_t f0, f1; int32_t bar; const mg_section *sec; char chord[13]; int8_t mode, key; uint16_t bpm; } mg_view;

typedef struct {
    mg_set    set;           /* change freely */
    float     cur[3];        /* where the music is now */
    int       moving, playing, wait, bars;
    int       crossing, fresh;  /* 1: two pieces at once; the settings ask for a new one */
    int       deck;             /* where the current piece plays: its parts start at deck * MG_DECK */
    int       pieces;        /* begun so far: the parts are new ones after each */
    uint32_t  mutes, solo;   /* bits by track */
    int8_t    gain[MG_MAXTR]; /* dB by track, on top of its own level */
    double    next;          /* frame the next bar starts at */
    mg_view   view[MG_NVIEW]; int nview; /* the bars handed over, by bar % MG_NVIEW */
    mg_comp  *c;             /* the piece one hears: the new one from the middle of a crossing on */
    mg_synth *s;
    mg_bank  *bank;          /* or NULL */
    mg_sing  *sing;          /* or NULL; set after mg_player_init */
    mg_comp  *cs[2], *spare;
#ifndef MG_SMALL
    mg_bridge br;
#endif
    uint32_t  heard[8];      /* parts of the last bars, by bar % 8 */
    double    at[2];         /* in a crossing: where each piece's next bar begins */
    uint32_t  turn;          /* frame at which the new piece becomes the one shown */
    struct { int style, sub, loose, real, voice; uint32_t seed; } id[2]; /* what each deck holds */
    int       from;          /* the deck a crossing starts in */
    int       turned, leaving; uint32_t gone; /* the old deck is silent from this frame on */
} mg_player;

/* three composers and four lists of MG_MAXEV events; with MG_SMALL one and two, and a piece goes out before the next begins */
void mg_player_init(mg_player *p, mg_comp *c, mg_synth *s, mg_ev *ev, mg_bank *bank);
void mg_player_prepare(mg_player *p); /* not playing yet: writes the piece */
void mg_player_start(mg_player *p);   /* play the settings as they are; out of what sounds now, if it does */
void mg_player_restart(mg_player *p); /* the same, but from its first bar: what sounds now goes out first */
void mg_player_stop(mg_player *p);
int  mg_player_step(mg_player *p);    /* call often; 1 when it composed a bar */
void mg_player_mix(mg_player *p);     /* after a change of `mutes`, `solo` or `gain` */
const mg_view *mg_player_now(const mg_player *p, float *pos); /* NULL when silent */

#endif /* MG_PLAYER_H */
