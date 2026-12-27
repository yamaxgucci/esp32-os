/*
 * MUSICGEN - the screen: 320x240, for a finger or for keys.
 *
 * Nothing here knows how pixels reach the glass.  The owner asks for a dirty
 * rectangle and has it painted a band at a time into memory of its own, so a
 * board without a framebuffer needs ten kilobytes and no more - and the host
 * can take the same pictures (host/mgshot.c).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef MG_UI_H
#define MG_UI_H

#include "mg_player.h"

#define MG_W 320
#define MG_H 240

typedef struct { int16_t x, y, w, h; } mg_rect;
#define MG_NPLACES 19 /* of all styles together */
typedef struct { int8_t gain[MG_MAXTR]; uint16_t mutes; } mg_parts; /* what the listener did to the parts of a place */
enum { MGP_MAIN, MGP_STYLE, MGP_PARTS, MGP_MORE, MGP_SEED };

typedef struct {
    mg_player *p;
    int      typed;               /* the number being entered, 0: none yet */
    int      page, cursor, keys;  /* the cursor shows once a key was used */
    int      en, solo, drag;      /* drag: 1 the mood, 2 the force, 3 a part touched, 4 its volume */
    int      part, x0, gain0;     /* which part, from where */
    int      treble, volume;      /* dB */
    mg_parts parts[MG_NPLACES];   /* of the places left; the one playing is in the player */
    int      nosound;             /* nothing on this machine plays sound */
    int      load;                /* percent of a block, for the corner */
    float    meter[MG_MAXTR];
    int32_t  shownbar; int shownpos, shownpiece;
    uint32_t last, rnd;
    mg_rect  dirty[12]; int nd;
} mg_ui;

void mg_ui_init(mg_ui *u, mg_player *p, uint32_t rnd);
void mg_ui_style(mg_ui *u, int style);        /* set it, in its own mood */
void mg_ui_go(mg_ui *u, int style, int sub);  /* to a place, with its own volumes */
/* everything the listener has set, as bytes to keep; load: 0 if they are not from here */
#define MG_KEEP 400
int  mg_ui_save(mg_ui *u, uint8_t *to);
int  mg_ui_load(mg_ui *u, const uint8_t *from, int size);
void mg_ui_all(mg_ui *u);                     /* paint everything again */
void mg_ui_down(mg_ui *u, int x, int y);
void mg_ui_move(mg_ui *u, int x, int y);
void mg_ui_up(mg_ui *u);
int  mg_ui_key(mg_ui *u, int keycode, int down_repeat); /* 1: leave the program */
void mg_ui_tick(mg_ui *u, uint32_t ms);       /* meters and the bar line */
int  mg_ui_take(mg_ui *u, mg_rect *r);        /* next dirty rectangle, 0 if none */
void mg_ui_band(const mg_ui *u, uint16_t *px, mg_rect r); /* RGB565, r.w a row */

#endif /* MG_UI_H */
