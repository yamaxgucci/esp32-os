/*
 * MORPH - the screen: 320x240, for fingers (five at once), a mouse, or keys.
 *
 * Nothing here knows how pixels reach the glass or what a file is.  A page is
 * a list of things; each has a number made of all that it shows, and one whose
 * number has changed is painted again.  The owner asks for a dirty rectangle
 * and has it painted a band at a time.  What the screen cannot do itself it
 * puts into `wish`.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MORPH_UI_H
#define MORPH_UI_H

#include "wt.h"
#include "wt_factory.h"

#define MUI_W 320
#define MUI_H 240
#define MUI_FINGERS 5
#define MUI_FILES 40

typedef struct { int16_t x, y, w, h; } mui_rect;
typedef struct { mui_rect r; uint8_t kind; int16_t id, v; } mui_item;

enum { MP_HOME, MP_OSC, MP_FILT, MP_ENV, MP_LFO, MP_MATRIX, MP_FX, MP_N };
enum { MO_NONE, MO_CHOICE, MO_TABLES, MO_WAVES, MO_FORMULA, MO_PRESETS, MO_NAME, MO_SETUP, MO_SOURCE, MO_GROUP, MO_TARGET };
/* arg says which: an oscillator, a file of the list */
enum { MW_NONE, MW_TABLE, MW_SAMPLE, MW_WAVES, MW_MINE, MW_OPEN, MW_SAVE, MW_KILL, MW_QUIT };

typedef struct mui {
    wt        *s;
    wt_preset *t;                       /* names and sources; the numbers are in s->p */
    void     (*note)(void *, int key, int vel); void *arg_;
    int        en, page, over, tab[MP_N], fx, oct, preset, cat, touched;
    int        sel;                     /* the knob the arrows turn */
    int        what, slot, group, from; /* for the lists over the page */
    int        assign;                  /* a source waiting to be given to a knob */
    /* files, told by the owner */
    char       file[MUI_FILES][32]; int nfile, more;
    char       mine[MUI_FILES][20]; int nmine;
    int        wish, arg;
    int        load, voices, busy;      /* percent; busy: percent of a table being made, 0 none */
    char       out[24]; int midi, wavfor;
    const char *say; uint32_t sayto;
    char       text[120]; int caret, partials; wt_expr e; int bad;
    float      look[3][96];
    struct { uint8_t on, moved, kind; int16_t id, x0, y0, x, y, v0, item; int key; } f[MUI_FINGERS];
    int        tapid; uint32_t tapat;
    uint8_t    kbd[256]; uint32_t down[4];
    volatile uint32_t wire[4];          /* keys held down on the MIDI side: written there, shown here */
    uint32_t   ms, slow;
    int8_t     ghost[7][80], line[80], scope[150]; const wt_table *ghostof; int ghosto;
    uint8_t    curve[2][156]; uint32_t curveof;
    const int16_t *pcm;                 /* the last block, for the scope */
    mui_item   it[90]; uint32_t was[90]; int n, waslen;
    mui_rect   dirty[24]; int nd;
    uint8_t    ka[32][32], kc[32][32]; /* a knob: the angle; how much of the ring, and in the upper half of the outer ring */
} mui;

void mui_init(mui *u, wt *s, wt_preset *t);
void mui_all(mui *u);
void mui_down(mui *u, int finger, int x, int y);
void mui_move(mui *u, int finger, int x, int y);
void mui_up(mui *u, int finger);
int  mui_key(mui *u, int keycode, int ch, int repeat);  /* 1: leave the program */
void mui_keyup(mui *u, int keycode);
void mui_preset(mui *u, int i);                         /* one of the factory */
void mui_say(mui *u, const char *ru, const char *en);
void mui_loaded(mui *u);                                /* another preset: everything is to be shown anew */
void mui_tick(mui *u, uint32_t ms);
int  mui_take(mui *u, mui_rect *r);
void mui_band(mui *u, uint16_t *px, mui_rect r);        /* RGB565, r.w a row */

#endif /* MORPH_UI_H */
