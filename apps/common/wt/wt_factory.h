/*
 * wt - what it comes with.  The tables are formulas like those a person types,
 * so each can be opened and changed; nothing here is taken from anybody's
 * collection.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef WT_FACTORY_H
#define WT_FACTORY_H

#include "wt.h"

typedef struct { const char *ru, *en; uint8_t partials; const char *text; } wt_ftable;
extern const wt_ftable wt_ftables[];
extern const int       wt_nftables;

enum { WC_BASS, WC_LEAD, WC_PAD, WC_KEYS, WC_FX, WT_NCAT };
typedef struct { uint8_t cat; const char *ru, *en, *text; } wt_fpreset; /* text as in wt_preset.c, without its first line; for wt_fpreset_get, it may lie where bytes cannot be read */
extern const wt_fpreset wt_fpresets[];
extern const int        wt_nfpresets;
int wt_fpreset_get(int i, int en, wt_preset *to);

#endif /* WT_FACTORY_H */
