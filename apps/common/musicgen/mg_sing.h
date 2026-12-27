/*
 * MUSICGEN - a voice for the melody of the lo-fi pieces: scat, sung anew.
 *
 * MUSICGEN.VOX, when there is one, holds a dozen syllables taken apart into the
 * loudness of their harmonics and of their breath.  A syllable is chosen for
 * every note by its pitch and length, and the note is put together from it a
 * bar or two before it is due, on the composer's side: to the synthesizer it is
 * a finished recording, the cheapest voice there is.
 *
 * The file is made by the browser version (tools/voice/packv.py there) and is not part
 * of this repository.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MG_SING_H
#define MG_SING_H

#include "mg.h"
#include "mg_synth.h"

typedef struct mg_sing mg_sing;

size_t mg_sing_size(void);
/* `file` stays where it is; `ring`: room for the notes on their way, four seconds or more.  0: not our file */
int    mg_sing_init(mg_sing *g, const uint8_t *file, uint32_t size, int16_t *ring, int nring);
void   mg_sing_reset(mg_sing *g);              /* a new piece: time starts again */
void   mg_sing_dress(mg_sing *g, mg_comp *c);  /* before mg_next: the voice takes the melody */
void   mg_sing_bar(mg_comp *c);                /* mg_compose.c: a syllable for every note of it */
/* a note due at frame `f`, `now` being heard: a place in the table for the synthesizer, -1 when there is no room */
int    mg_sing_ask(mg_sing *g, const mg_ev *e, uint32_t f, uint32_t now);
/* puts a little more of those asked for together; 0: nothing is left to do.  `sn`: a sine of 1024 */
int    mg_sing_work(mg_sing *g, const float *sn);
const mg_sung *mg_sing_table(const mg_sing *g);

#endif /* MG_SING_H */
