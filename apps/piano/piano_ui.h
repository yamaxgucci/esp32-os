/*
 * PIANO - the screen: 320x240, for fingers (five at once), a mouse, or keys.
 *
 * Knows neither the system nor the engine: it is told what sounds, and tells
 * what is played and how the knobs stand.  What has changed is painted
 * again, a rectangle at a time, a band at a time.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef PIANO_UI_H
#define PIANO_UI_H

#include <stdint.h>

#define PUI_W 320
#define PUI_H 240
#define PUI_FINGERS 5

typedef struct { int16_t x, y, w, h; } pui_rect;
enum { PK_VOLUME, PK_TOUCH, PK_TONE, PK_STRINGS, PK_ROOM, PK_PAD, PK_FILTER, PK_ATTACK, PK_RELEASE, PK_N };
#define PK_PIANO PK_PAD                        /* so many are the piano's, the rest are the pad's: the second page */

typedef struct pui {
    void    (*note)(void *, int key, int vel); /* 0: let go */
    void    (*pedal)(void *, int down);
    void     *arg;
    int       en, knob[PK_N], knobs, page;     /* 0..100; knobs: how many of the piano's there are to turn; page: 0 its own, 1 the pad's */
    int       demo, quit;                      /* asked for by the buttons */
    int       foot;                            /* the pedal of the screen */
    int       voice, voices;                   /* which piano; how many there are */
    /* told by the owner */
    uint32_t  rings[3];                        /* strings that sound, from key 21 */
    int       lift, load, notes;               /* percent, percent, how many */
    char      out[20];
    int       midi;
    /* its own */
    int       oct, sel;
    uint32_t  down[4], wire[4];                /* keys held here; by MIDI: written by the owner */
    struct { uint8_t on, what; int8_t id; int16_t x, y, v0, key; } f[PUI_FINGERS];
    uint8_t   kbd[256], whole;
    uint32_t  shown[44];                       /* what each piece looked like when it was painted */
    uint32_t  ms, tapat; int tapid;
    uint8_t   ka[32][32], kc[32][32];
} pui;

void pui_init(pui *u);
void pui_all(pui *u);                          /* paint everything */
int  pui_take(pui *u, pui_rect *r);            /* something to paint, or 0 */
void pui_band(pui *u, uint16_t *px, pui_rect r);
void pui_tick(pui *u, uint32_t ms);
void pui_down(pui *u, int finger, int x, int y);
void pui_move(pui *u, int finger, int x, int y);
void pui_up(pui *u, int finger);
int  pui_key(pui *u, int code, int repeat);    /* 1: leave */
void pui_keyup(pui *u, int code);

#endif /* PIANO_UI_H */
