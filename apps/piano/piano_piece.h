/*
 * PIANO - the piece it plays by itself.  Said with PIECE_NOTE(key, velocity),
 * PIECE_PEDAL(0..127) and PIECE_FOOT, where the pedal is otherwise, so that
 * tools/pno/play.c plays the same on a computer.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
/* J. S. Bach, prelude in C, BWV 846: a bar is five notes, twice */
static const uint8_t k_bach[][5] = { { 60, 64, 67, 72, 76 }, { 60, 62, 69, 74, 77 }, { 59, 62, 67, 74, 77 }, { 60, 64, 67, 72, 76 }, { 60, 64, 69, 76, 81 }, { 60, 62, 66, 69, 74 }, { 59, 62, 67, 74, 79 }, { 59, 60, 64, 67, 72 }, { 57, 60, 64, 67, 72 }, { 50, 57, 62, 66, 72 },
    { 55, 59, 62, 67, 71 }, { 55, 58, 64, 67, 73 }, { 53, 57, 62, 69, 74 }, { 53, 56, 62, 65, 71 }, { 52, 55, 60, 67, 72 }, { 52, 53, 57, 60, 65 }, { 50, 53, 57, 60, 65 }, { 43, 50, 55, 59, 65 }, { 48, 52, 55, 60, 64 } };
#define BARS ((int)(sizeof k_bach / sizeof k_bach[0]))
static int s_at = -1, s_on[8];
static void piece(int ms) /* called with rising time; -1: stop */
{
    enum { STEP = 208 };
    static const uint8_t which[8] = { 0, 1, 2, 3, 4, 2, 3, 4 };
    const int at = ms < 0 ? -1 : ms / STEP % ((BARS + 1) * 16);
    if (at == s_at) return;
    s_at = at;
    const int bar = at / 16, i = at % 16;
    if (at < 0 || (i & 7) == 0) for (int k = 0; k < 8; k++) if (s_on[k]) { PIECE_NOTE(s_on[k], 0); s_on[k] = 0; }
    if (at < 0) { PIECE_PEDAL(PIECE_FOOT); return; }
    if (i == 0) PIECE_PEDAL(0);
    if (i == 1 || (i == 0 && bar == BARS)) PIECE_PEDAL(127);
    if (bar == BARS) { if (i < 6) { static const uint8_t c[6] = { 36, 48, 55, 60, 64, 72 }; s_on[i] = c[i]; PIECE_NOTE(c[i], 58); } return; }
    if (i > 2 && s_on[(i & 7) - 1] && (i & 7) > 2) { PIECE_NOTE(s_on[(i & 7) - 1], 0); s_on[(i & 7) - 1] = 0; }
    const int k = k_bach[bar][which[i & 7]], far = bar > 9 ? bar - 9 : 9 - bar;
    s_on[i & 7] = k;
    PIECE_NOTE(k, 78 - far * 2 + ((i & 7) == 0 ? 8 : 0) - (i * 7 + bar * 5) % 6);
}
