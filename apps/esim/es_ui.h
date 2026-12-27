/*
 * ESIM - the screen of the test card, 320x240, drawn a band at a time.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef ES_UI_H
#define ES_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "eu_card.h"

#define ES_W 320
#define ES_H 240

enum { ES_NOTHING, ES_ENABLE, ES_DISABLE, ES_DELETE, ES_CABLE, ES_QUIT };

typedef struct {
    eu_card_t *card;
    int        state; /* EU_OK... */
    bool       en, cable;
    int        sel, page;
    int        ask;      /* ES_DISABLE or ES_DELETE: "are you sure" is up */
    int        down;     /* the button under the finger */
    char       say[72];  /* instead of the line that says it is a test card */
    char       eid[33];
    uint8_t    n, slot[EU_PROFILES];
    char       name[EU_PROFILES][44], by[EU_PROFILES][28], iccid[EU_PROFILES][21];
    int16_t    y0, y1;   /* what has to be drawn again */
    int        percent;  /* of a download, or -1 */
} es_ui_t;

/* The card changed: read it again. */
void es_ui_refresh(es_ui_t *u);
void es_ui_dirty(es_ui_t *u, int y0, int y1);
void es_ui_say(es_ui_t *u, const char *what);
/* The download went on; draws again only when the bar would look different. */
void es_ui_progress(es_ui_t *u);
/* Rows y..y+h of the picture into px, ES_W a row. */
void es_ui_band(const es_ui_t *u, uint16_t *px, int y, int h);

/* What the person asked for, ES_ENABLE.. with u->sel saying of which. */
int es_ui_key(es_ui_t *u, int key);
int es_ui_down(es_ui_t *u, int x, int y);
int es_ui_up(es_ui_t *u, int x, int y);

#endif /* ES_UI_H */
