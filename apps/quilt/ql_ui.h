/*
 * QUILT - the screen: 320x240 and larger, for fingers (five at once), a mouse
 * or keys.
 *
 * Nothing here knows how pixels reach the glass or what a file is.  A page is a
 * list of things; each has a number made of all that it shows, and one whose
 * number or place has changed is painted again.  The owner asks for a dirty
 * rectangle and has it painted a band at a time.  What the screen cannot do
 * itself it puts into `wish`.
 *
 * It edits the song itself (dw_song.c) between lock and unlock, and tells the
 * sound through the engine's first ring: it lives on the owner's thread.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef QL_UI_H
#define QL_UI_H

#include "dw.h"

#define Q_FINGERS 5
#define Q_FILES 48
#define Q_ITEMS 200

typedef struct { int16_t x, y, w, h; } q_rect;
typedef struct { q_rect r; uint8_t kind, st; int16_t id; } q_item;

enum { QP_SCENES, QP_CLIP, QP_SOUND, QP_MIX, QP_FILE, QP_N };
/* what is over the page: a list of something, or a name being typed */
enum { QO_NONE, QO_PRESET, QO_KIND, QO_VALUE, QO_LANE, QO_CLIP, QO_OPEN, QO_MID, QO_WAV, QO_INST, QO_OUT, QO_DEMO, QO_QUIT, QO_NEW, QO_NAME };
/* arg: which of the list.  QW_LIST: fill `file` for the list `arg` that is open now */
enum { QW_NONE, QW_LIST, QW_OPEN, QW_SAVE, QW_NEW, QW_DEMO, QW_MIDOUT, QW_MIDIN, QW_WAVOUT, QW_WAV, QW_INST, QW_OUT, QW_AUREC, QW_QUIT };

typedef struct qui {
    dw      *d;
    dw_song *s;
    dw_undo *un;
    int      w, h, en;
    int      page, over, wish, arg;
    int      tr, sc;               /* what is chosen: a track, a scene */
    int      sel;                  /* 0 a cell, 1 the scene, 2 the track */
    int      from;                 /* the first scene on the screen */
    int      song, count, sync;    /* play the song, not the scene; count in; MIDI clock */
    int      tool, grid, zoom, top, left, piano, oct, reg, lk, group, mix; /* tool: 0 draws, 1 loudness, 2 a knob's lane */
    int      len;                  /* of the next note, ticks */
    int      cut[2];               /* a cell kept for pasting, -1 none */
    int      lfrom, lmax;          /* the list's first line, how far it goes */
    char     file[Q_FILES][DW_PATH]; int nfile, more;
    char     out[8][24]; int nout; /* who can be played to */
    const char *say; char said[64]; uint32_t sayto; /* a word to the person */
    char     text[24]; int naming; /* 0 the song, 1 the track, 2 the scene */
    int      load, busy; uint32_t gaps; /* percent; busy 1..100: something long is done */
    uint32_t rev, kept;            /* the song has changed as often as this; when it was saved */
    struct { uint8_t on, kind, moved, how; int16_t id, x0, y0, x, y; int v0, v1; int key; uint32_t at; } f[Q_FINGERS];
    int      lasttap; uint32_t lastat;
    uint8_t  kbd[256]; uint32_t down[4]; /* keys held by hand, a bit each */
    uint32_t ms, slow; float meter[DW_TRACKS + 2];
    uint32_t sum[DW_CLIPS], sumrev;
    q_item   it[Q_ITEMS], was[Q_ITEMS]; uint32_t hash[Q_ITEMS]; int n, nwas, all;
    q_rect   dirty[32]; int nd;
    int      marked;               /* this gesture is in the undo already */
} qui;

void qui_init(qui *u, dw *d, dw_undo *un, int w, int h);
void qui_all(qui *u);
void qui_opened(qui *u);           /* the song is another one */
void qui_down(qui *u, int finger, int x, int y);
void qui_move(qui *u, int finger, int x, int y);
void qui_up(qui *u, int finger);
int  qui_key(qui *u, int keycode, int ch, int ctrl, int repeat);
void qui_keyup(qui *u, int keycode);
void qui_say(qui *u, const char *ru, const char *en);
void qui_tick(qui *u, uint32_t ms);
int  qui_take(qui *u, q_rect *r);
void qui_band(qui *u, uint16_t *px, q_rect r); /* RGB565, r.w a row */
int  qui_drums(const qui *u, int t);
/* for the check on a PC: words that do not fit their place, told to `one` */
extern void (*qui_tight)(const char *text, int has, int needs);

#endif /* QL_UI_H */
