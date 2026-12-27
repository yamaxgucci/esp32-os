/*
 * MUSICGEN - sounds measured elsewhere, put together again here.
 *
 * MUSICGEN.BNK, when there is one beside the program, holds no recording: for
 * every sound a list of tones, each with its own path of pitch and loudness,
 * and the loudness of noise in some twenty bands.  mg_live.c plays them as they
 * stand, so the file may stay in flash.  It also says which part of which place
 * plays what, and which presets it has something better for.  Without it the parts play presets.
 *
 * It is made by the browser version (tools/bank.js there) and is not part of
 * this repository.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MG_BANK_H
#define MG_BANK_H

#include "mg.h"
#include "mg_synth.h"

#define MG_POOL 64 /* regions of all parts of a piece; the most there is is 53 */

typedef struct {
    const uint8_t *f;     /* the file, in memory or in flash */
    int       ns, nb, nr;
    mg_inst  *inst;       /* MG_DECKS * MG_DECK, read by the synthesizer */
} mg_bank;

/* 0 when the file is not one of ours */
int  mg_bank_init(mg_bank *b, const uint8_t *file, uint32_t size, mg_inst *inst);
/* before mg_next: gives the parts of a new piece their sounds.  `deck` 0/1. */
int  mg_bank_dress(mg_bank *b, mg_comp *c, int deck);

#endif /* MG_BANK_H */
