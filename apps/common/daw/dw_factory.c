/*
 * QUILT's engine - the sounds a track may begin with.  Each is what differs
 * from the plain track: pairs of a knob and its place.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "dw.h"
#include <string.h>

#define E 255
#define P(...) (const uint8_t[]){ __VA_ARGS__, E }
#define V DK_VA
#define S DK_PCM

/* cat: 0 bass, 1 lead, 2 keys, 3 pad, 4 effects, 5 drums */
const dw_preset dw_presets[] = {
    { "Круглый бас", "Round bass", V, 0, P(DP_W1, 1, DP_OCT, 1, DP_W2, 0, DP_SEMI, 24, DP_FINE, 68, DP_MIX, 36, DP_SUB, 70, DP_CUT, 48, DP_RES, 24, DP_FENV, 86, DP_FD, 58, DP_FS, 10, DP_AA, 2, DP_AS, 90, DP_AR, 30, DP_MODE, 1), 0 },
    { "Кислота", "Acid", V, 0, P(DP_W1, 0, DP_OCT, 1, DP_MIX, 0, DP_CUT, 40, DP_RES, 104, DP_FENV, 100, DP_FD, 62, DP_FS, 0, DP_DRV, 50, DP_AA, 0, DP_AD, 80, DP_AS, 70, DP_AR, 20, DP_MODE, 2, DP_GLIDE, 52, DP_VELF, 70), 0 },
    { "Глубина", "Depth", V, 0, P(DP_W1, 3, DP_OCT, 1, DP_W2, 2, DP_SEMI, 24, DP_MIX, 30, DP_SUB, 50, DP_CUT, 70, DP_RES, 0, DP_FENV, 74, DP_AA, 6, DP_AS, 110, DP_AR, 36, DP_MODE, 1), 0 },
    { "Рык", "Growl", V, 0, P(DP_W1, 4, DP_OCT, 1, DP_W2, 1, DP_FINE, 80, DP_MIX, 50, DP_SUB, 60, DP_CUT, 58, DP_RES, 40, DP_FENV, 84, DP_DRV, 70, DP_LRATE, 71, DP_LCUT, 30, DP_AS, 110, DP_AR, 30, DP_MODE, 1), 0 },
    { "Щипок", "Pluck bass", V, 0, P(DP_W1, 1, DP_OCT, 1, DP_PW, 40, DP_MIX, 24, DP_CUT, 44, DP_RES, 36, DP_FENV, 98, DP_FD, 48, DP_FS, 0, DP_AA, 0, DP_AD, 72, DP_AS, 0, DP_AR, 36), 0 },
    { "Соло-пила", "Saw lead", V, 1, P(DP_W1, 0, DP_W2, 0, DP_FINE, 76, DP_MIX, 60, DP_CUT, 88, DP_RES, 28, DP_FENV, 78, DP_AS, 100, DP_AR, 46, DP_MODE, 2, DP_GLIDE, 44, DP_LRATE, 86, DP_LPIT, 12, DP_DLY, 40), 0 },
    { "Свист", "Whistle", V, 1, P(DP_W1, 3, DP_W2, 2, DP_SEMI, 36, DP_MIX, 20, DP_NOISE, 10, DP_CUT, 100, DP_RES, 10, DP_FENV, 64, DP_AA, 30, DP_AS, 110, DP_AR, 50, DP_MODE, 2, DP_GLIDE, 50, DP_LRATE, 88, DP_LPIT, 16, DP_REV, 50), 0 },
    { "Чип", "Chip", V, 1, P(DP_W1, 1, DP_PW, 30, DP_MIX, 0, DP_CUT, 120, DP_RES, 0, DP_FENV, 64, DP_AA, 0, DP_AD, 60, DP_AS, 80, DP_AR, 20, DP_LRATE, 90, DP_LPIT, 10, DP_LPW, 40, DP_FTYPE, 1), 0 },
    { "Квинта", "Fifth", V, 1, P(DP_W1, 0, DP_W2, 1, DP_SEMI, 31, DP_MIX, 54, DP_CUT, 80, DP_RES, 40, DP_FENV, 90, DP_FD, 66, DP_FS, 40, DP_AS, 90, DP_AR, 50, DP_DLY, 36), 0 },
    { "Стеклянные клавиши", "Glass keys", V, 2, P(DP_W1, 2, DP_W2, 3, DP_SEMI, 43, DP_MIX, 30, DP_CUT, 86, DP_RES, 14, DP_FENV, 82, DP_FD, 60, DP_FS, 10, DP_AA, 0, DP_AD, 88, DP_AS, 0, DP_AR, 64, DP_REV, 40), 0 },
    { "Орган", "Organ", V, 2, P(DP_W1, 3, DP_W2, 3, DP_SEMI, 36, DP_FINE, 65, DP_MIX, 52, DP_SUB, 50, DP_CUT, 110, DP_RES, 0, DP_FENV, 64, DP_AA, 4, DP_AS, 127, DP_AR, 16, DP_VELA, 0, DP_LRATE, 88, DP_LPIT, 6), 0 },
    { "Щипковые", "Plucks", V, 2, P(DP_W1, 4, DP_W2, 1, DP_SEMI, 36, DP_MIX, 34, DP_CUT, 56, DP_RES, 30, DP_FENV, 100, DP_FD, 52, DP_FS, 0, DP_AA, 0, DP_AD, 76, DP_AS, 0, DP_AR, 56, DP_DLY, 44, DP_REV, 30), 0 },
    { "Струнные", "Strings", V, 3, P(DP_W1, 4, DP_W2, 0, DP_FINE, 78, DP_MIX, 50, DP_CUT, 78, DP_RES, 6, DP_FENV, 70, DP_AA, 70, DP_AS, 110, DP_AR, 84, DP_FX, DF_CHORUS, DP_FXA, 60, DP_FXB, 40, DP_REV, 50), 0 },
    { "Тёплое облако", "Warm cloud", V, 3, P(DP_W1, 1, DP_W2, 0, DP_FINE, 74, DP_MIX, 60, DP_SUB, 30, DP_CUT, 56, DP_RES, 16, DP_FENV, 78, DP_FA, 88, DP_FD, 100, DP_FS, 60, DP_AA, 84, DP_AS, 110, DP_AR, 94, DP_LRATE, 34, DP_LPW, 60, DP_LCUT, 10, DP_REV, 70), 0 },
    { "Ледник", "Glacier", V, 3, P(DP_W1, 2, DP_W2, 1, DP_SEMI, 43, DP_FINE, 72, DP_MIX, 34, DP_NOISE, 16, DP_FTYPE, 2, DP_CUT, 74, DP_RES, 44, DP_FENV, 64, DP_AA, 90, DP_AS, 120, DP_AR, 100, DP_LRATE, 28, DP_LCUT, 40, DP_REV, 90, DP_DLY, 40), 0 },
    { "Аккорд рейва", "Rave stab", V, 2, P(DP_W1, 4, DP_W2, 0, DP_SEMI, 36, DP_FINE, 84, DP_MIX, 46, DP_CUT, 76, DP_RES, 30, DP_FENV, 92, DP_FD, 58, DP_FS, 20, DP_AA, 0, DP_AD, 70, DP_AS, 30, DP_AR, 44, DP_FX, DF_DRIVE, DP_FXA, 34, DP_FXB, 80, DP_REV, 40), 0 },
    { "Ветер", "Wind", V, 4, P(DP_MIX, 0, DP_W1, 3, DP_NOISE, 120, DP_FTYPE, 2, DP_CUT, 70, DP_RES, 90, DP_FENV, 64, DP_KEYT, 127, DP_AA, 96, DP_AS, 120, DP_AR, 100, DP_LRATE, 26, DP_LCUT, 60, DP_REV, 80), 0 },
    { "Взлёт", "Riser", V, 4, P(DP_W1, 4, DP_NOISE, 60, DP_MIX, 30, DP_CUT, 30, DP_RES, 60, DP_FENV, 120, DP_FA, 120, DP_FS, 127, DP_AA, 100, DP_AS, 127, DP_AR, 60, DP_REV, 60), 0 },
    { "Сигнал", "Beacon", V, 4, P(DP_W1, 3, DP_MIX, 0, DP_LRATE, 96, DP_LWAVE, 2, DP_LPIT, 80, DP_CUT, 110, DP_FENV, 64, DP_AS, 100, DP_AR, 40, DP_DLY, 60), 0 },
    { "Ударные: ритм-бокс", "Drums: box", S, 5, P(DP_CUT, 127, DP_RES, 0, DP_FENV, 64, DP_AA, 0, DP_AS, 127, DP_AR, 60, DP_KEYT, 0, DP_VELF, 0), "*0" },
    { "Ударные: комната", "Drums: room", S, 5, P(DP_CUT, 127, DP_RES, 0, DP_FENV, 64, DP_AA, 0, DP_AS, 127, DP_AR, 60, DP_KEYT, 0, DP_VELF, 0, DP_REV, 30), "*1" },
    { "Ударные: грязь", "Drums: dirt", S, 5, P(DP_CUT, 127, DP_RES, 0, DP_FENV, 64, DP_AA, 0, DP_AS, 127, DP_AR, 60, DP_KEYT, 0, DP_VELF, 0, DP_FX, DF_DRIVE, DP_FXA, 60, DP_FXB, 90), "*0" },
    { "Электропиано", "Electric piano", S, 2, P(DP_CUT, 96, DP_RES, 0, DP_FENV, 80, DP_FD, 80, DP_FS, 0, DP_AA, 0, DP_AD, 100, DP_AS, 0, DP_AR, 60, DP_VELF, 60, DP_FX, DF_CHORUS, DP_FXA, 40, DP_FXB, 50, DP_REV, 34), "*2" },
    { "Бас-гитара", "Bass guitar", S, 0, P(DP_CUT, 80, DP_RES, 0, DP_FENV, 78, DP_FD, 70, DP_FS, 10, DP_AA, 0, DP_AD, 98, DP_AS, 0, DP_AR, 34, DP_VELF, 50, DP_FX, DF_COMP, DP_FXA, 50, DP_FXB, 50), "*3" },
    { "Хор", "Choir", S, 3, P(DP_CUT, 100, DP_RES, 0, DP_FENV, 64, DP_AA, 76, DP_AS, 120, DP_AR, 84, DP_LRATE, 80, DP_LPIT, 8, DP_REV, 80), "*4" },
    { "Колокольчики", "Bells", S, 2, P(DP_CUT, 127, DP_RES, 0, DP_FENV, 64, DP_AA, 0, DP_AD, 104, DP_AS, 0, DP_AR, 90, DP_REV, 60, DP_DLY, 30), "*5" },
};
const int dw_npresets = (int)(sizeof dw_presets / sizeof dw_presets[0]);

void dw_preset_put(dw_song *s, int t, int preset, int en)
{
    if (preset < 0 || preset >= dw_npresets) return;
    const dw_preset *f = &dw_presets[preset];
    dw_track        *r = &s->tr[t], was = *r;
    dw_track_init(s, t, f->kind);
    for (const uint8_t *p = f->p; *p != E; p += 2) r->p[p[0]] = p[1];
    if (f->inst) { size_t n = strlen(f->inst); memcpy(r->inst, f->inst, n + 1); }
    r->preset = (uint8_t)preset;
    /* what belongs to the place in the mix stays */
    if (was.kind == f->kind) { r->p[DP_VOL] = was.p[DP_VOL]; r->p[DP_PAN] = was.p[DP_PAN]; r->mute = was.mute; r->solo = was.solo; }
    const char *n = en ? f->en : f->ru;
    size_t      i = 0;
    for (; n[i] && i + 1 < sizeof r->name; i++) r->name[i] = n[i];
    while (i > 0 && n[i] && ((uint8_t)n[i] & 0xC0) == 0x80) i--;
    r->name[i] = 0;
}
