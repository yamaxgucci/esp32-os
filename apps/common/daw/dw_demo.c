/*
 * QUILT's engine - three songs to begin with, written for it: a night ride with
 * all four kinds of tracks, a slow one with swing, and an acid one.
 *
 * A line is a string, a sixteenth a letter: 0-9 a-z semitones above the root,
 * '-' the note before goes on, '.' nothing.  A drum's: o x X, soft to loud.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include "dw_math.h"
#include <string.h>

const char *const dw_demo_ru[DW_DEMOS] = { "Ночной трамвай", "Тёплый дождь", "Кислый лифт" };
const char *const dw_demo_en[DW_DEMOS] = { "Night tram", "Warm rain", "Acid lift" };

static dw_clip *clip(dw_song *s, int sc, int t, int bars)
{
    const int k = dw_clip_new(s, sc, t, bars * dw_bar(s));
    return k < 0 ? NULL : &s->clip[k];
}
static void again(dw_song *s, int sc0, int t, int sc1) { if (sc1 < DW_SCENES && t < DW_TRACKS) (void)dw_clip_copy(s, sc0, t, sc1, t); }
static void hits(dw_song *s, dw_clip *c, int key, const char *p)
{
    if (!c) return;
    const int n = (int)strlen(p);
    for (int i = 0; i * DW_STEP < c->len; i++) { const char x = p[i % n]; if (x != '.') (void)dw_note_add(s, c, i * DW_STEP, 12, key, x == 'X' ? 118 : x == 'x' ? 96 : 58); }
}
static void line(dw_song *s, dw_clip *c, int root, const char *p, int vel)
{
    if (!c) return;
    int last = -1;
    for (int i = 0; p[i] && i * DW_STEP < c->len; i++) {
        const char x = p[i];
        if (x == '-') { if (last >= 0) for (int k = 0; k < c->n; k++) if (c->note[k].at == last * DW_STEP && c->note[k].key >= root) c->note[k].len = (uint16_t)((i - last + 1) * DW_STEP - 2); continue; }
        last = -1;
        if (x == '.') continue;
        last = i;
        (void)dw_note_add(s, c, i * DW_STEP, DW_STEP - 2, root + (x <= '9' ? x - '0' : x - 'a' + 10), vel + (i % 4 == 0 ? 10 : 0));
    }
}
/* notes of a chord in a string of semitones, from a sixteenth for so many */
static void chord(dw_song *s, dw_clip *c, int at, int len, int root, const char *p, int vel)
{
    if (c) for (; *p; p++) (void)dw_note_add(s, c, at * DW_STEP, len * DW_STEP - 3, root + (*p <= '9' ? *p - '0' : *p - 'a' + 10), vel);
}
static void sweep(dw_clip *c, int knob, int a, int b)
{
    if (!c) return;
    const int l = dw_lane_of(c, knob, 1), n = c->len / DW_STEP;
    for (int i = 0; i < n; i++) dw_lane_set(c, l, i, a + (b - a) * i / (n > 1 ? n - 1 : 1));
}
static int preset(const char *en) { for (int i = 0; i < dw_npresets; i++) if (!strcmp(dw_presets[i].en, en)) return i; return 0; }
static void track(dw_song *s, int t, const char *sound, int vol, int pan) { dw_preset_put(s, t, preset(sound), 0); s->tr[t].p[DP_VOL] = (uint8_t)vol; s->tr[t].p[DP_PAN] = (uint8_t)pan; }
static void named(char *to, size_t n, const char *x) { size_t i = 0; for (; x[i] && i + 1 < n; i++) to[i] = x[i]; to[i] = 0; }

static void tram(dw_song *s) /* A minor, four bars: Am F C G */
{
    static const char *const nm[7] = { "In", "Verse", "Full", "Break", "Full 2", "Out", "" };
    s->tempo = 1180; s->ntr = DW_TRACKS; s->nsc = 6;
    s->g[DG_DTIME] = 3; s->g[DG_DFB] = 56; s->g[DG_RSIZE] = 84; s->g[DG_PUSH] = 20;
    track(s, 0, "Drum box", 100, 64);
    track(s, 1, "Round bass", 104, 64);
    s->tr[1].p[DP_FX] = DF_PUMP; s->tr[1].p[DP_FXA] = 60; s->tr[1].p[DP_FXB] = 70;
    track(s, 2, "Plucks", 112, 44);
    track(s, 3, "Strings", 92, 64);
#if DW_TRACKS > 4
    track(s, 4, "Saw lead", 104, 70);
    track(s, 5, "Bells", 110, 84);
    dw_track_init(s, 6, DK_AUDIO); named(s->tr[6].name, DW_NAME, "ВОЗДУХ"); s->tr[6].p[DP_VOL] = 86; s->tr[6].p[DP_REV] = 40;
    dw_track_init(s, 7, DK_MIDI); named(s->tr[7].name, DW_NAME, "MORPH"); named(s->tr[7].out, sizeof s->tr[7].out, "MORPH"); s->tr[7].prog = 2;
#endif
    for (int i = 0; i < 6; i++) { named(s->sc[i].name, sizeof s->sc[i].name, nm[i]); s->sc[i].rep = i == 2 || i == 4 ? 2 : 1; }

    static const int root[4] = { 33, 29, 36, 31 }; /* A F C G */
    static const char *const tri[4] = { "037c", "047c", "047c", "047c" };
    dw_clip *c = clip(s, 1, 0, 1);
    hits(s, c, 36, "X...x...x...x..."); hits(s, c, 42, "..o...o...o...oo"); hits(s, c, 39, "....x.......x...");
    c = clip(s, 2, 0, 2);
    hits(s, c, 36, "X...x...x...x...X...x...x...x..o"); hits(s, c, 42, "o.o.o.o.o.o.o.oo"); hits(s, c, 46, "..x...x...x...x."); hits(s, c, 38, "....X.......X......oX..o....X.oo"); hits(s, c, 70, "xoxoxoxoxoxoxoxo");
    if (c) (void)dw_note_add(s, c, 0, 12, 49, 84);
    c = clip(s, 3, 0, 4);
    hits(s, c, 51, "x...o...x...o..."); hits(s, c, 37, "....o.......o.o.");
    if (c) for (int i = 0; i < 16; i++) (void)dw_note_add(s, c, (48 + i) * DW_STEP, 12, 38, 40 + i * 5); /* a roll into the next */
    again(s, 2, 0, 4); again(s, 1, 0, 5);

    c = clip(s, 1, 1, 4);
    for (int b = 0; b < 4; b++) for (int i = 0; i < 16; i++) if ("x..x..x.x..x..x."[i] == 'x') (void)dw_note_add(s, c, (b * 16 + i) * DW_STEP, 36, root[b] + (i == 14 ? 24 : 12), i == 0 ? 112 : 92);
    c = clip(s, 2, 1, 4);
    for (int b = 0; b < 4; b++) for (int i = 0; i < 8; i++) (void)dw_note_add(s, c, (b * 16 + i * 2) * DW_STEP, 34, root[b] + (i & 1 ? 24 : 12), i & 1 ? 84 : 108);
    sweep(c, DP_CUT, 46, 64);
    again(s, 2, 1, 4);
    c = clip(s, 3, 1, 4);
    for (int b = 0; b < 4; b++) (void)dw_note_add(s, c, b * 384, 380, root[b] + 12, 90);
    again(s, 3, 1, 5);

    c = clip(s, 0, 2, 4);
    for (int b = 0; b < 4; b++) for (int i = 0; i < 16; i++) { static const char o[] = "0213021302130132"; if (i % 4 != 3 || b == 3) (void)dw_note_add(s, c, (b * 16 + i) * DW_STEP, 20, root[b] + 24 + tri[b][o[i] - '0'] - (tri[b][o[i] - '0'] > '9' ? 'a' - 10 : '0'), i % 4 == 0 ? 100 : 74); }
    sweep(c, DP_CUT, 30, 60);
    again(s, 0, 2, 2); again(s, 0, 2, 4);
    c = s->cell[2][2] < DW_CLIPS ? &s->clip[s->cell[2][2]] : NULL; sweep(c, DP_CUT, 60, 70);
    c = s->cell[4][2] < DW_CLIPS ? &s->clip[s->cell[4][2]] : NULL; sweep(c, DP_CUT, 70, 60);

    c = clip(s, 0, 3, 4);
    for (int b = 0; b < 4; b++) chord(s, c, b * 16, 16, root[b] + 24, tri[b], 76);
    for (int i = 1; i < 6; i++) again(s, 0, 3, i);
#if DW_TRACKS > 4
    c = clip(s, 2, 4, 8);
    line(s, c, 69, "0---..3---2---0-" "3-----7---5---3-" "7-------5---3---" "2---------..2-3-" "0---..3---2---0-" "3-----7---8---a-" "c-------a---7---" "5---7---2-------", 84);
    c = clip(s, 4, 4, 8);
    line(s, c, 69, "c---..a---7---5-" "8-----7---5---3-" "7---7-5-3---7---" "a---------..a-b-" "c---..f---e---c-" "f-----e---c---a-" "c-------a---7---" "b---a---7-------", 88);
    c = clip(s, 0, 5, 4);
    line(s, c, 69, "..........c.....7.........8.........7...........3.........2.....", 70);
    again(s, 0, 5, 1); again(s, 0, 5, 3); again(s, 0, 5, 5);
    const int air = dw_file_of(s, DW_DEMO_WAV);
    for (int i = 0; i < 6; i++) if (i != 1) { c = clip(s, i, 6, 4); if (c && air >= 0) { c->nreg = 1; c->reg[0] = (dw_region){ .at = 0, .len = 0, .from = 0, .file = (uint8_t)air, .gain = i == 3 || i == 0 ? 100 : 80 }; } }
    c = clip(s, 2, 7, 4);
    for (int b = 0; b < 4; b++) for (int i = 0; i < 8; i++) { static const char o[] = "02130312"; const char x = tri[b][o[i] - '0']; (void)dw_note_add(s, c, (b * 16 + i * 2) * DW_STEP, 40, root[b] + 36 + (x > '9' ? x - 'a' + 10 : x - '0'), 70 + (i == 0) * 20); }
    if (c) sweep(c, 74, 40, 90);
    again(s, 2, 7, 3); again(s, 2, 7, 4);
#endif
}

static void rain(dw_song *s) /* D minor, four bars: Dm9 G13 Cmaj9 A7 */
{
    static const char *const nm[5] = { "In", "Rain", "Tune", "Dry", "End" };
    s->tempo = 780; s->swing = 62; s->nsc = 5; s->ntr = DW_TRACKS > 5 ? 6 : DW_TRACKS;
    s->g[DG_DTIME] = 5; s->g[DG_DFB] = 40; s->g[DG_RSIZE] = 70; s->g[DG_RDAMP] = 80; s->g[DG_PUSH] = 26;
    track(s, 0, "Live drums", 98, 64);
    track(s, 1, "Bass guitar", 104, 64);
    track(s, 2, "Electric piano", 100, 56);
    track(s, 3, "Bells", 96, 84);
#if DW_TRACKS > 5
    track(s, 4, "Choir", 86, 64);
    track(s, 5, "Whistle", 84, 50);
#endif
    for (int i = 0; i < 5; i++) { named(s->sc[i].name, sizeof s->sc[i].name, nm[i]); s->sc[i].rep = i == 1 || i == 2 ? 2 : 1; }
    dw_clip *c = clip(s, 1, 0, 2);
    hits(s, c, 36, "X.....o.x.o.....X.....o..xx....."); hits(s, c, 38, "....X.......X..o....X..o....X..."); hits(s, c, 42, "x.oox.oxx.oox.ox"); hits(s, c, 70, "..o...o...o...o.");
    again(s, 1, 0, 2);
    c = clip(s, 3, 0, 2);
    hits(s, c, 37, "....x.......x.o."); hits(s, c, 42, "x.o.x.o.x.o.x.o.");
    static const char *const bass[4] = { "0-----..0-.7..a-", "5-----..5-.c..5-", "a-----..a-.5..a-", "7-----..7-.b..1-" };
    c = clip(s, 1, 1, 4);
    if (c) for (int b = 0; b < 4; b++) for (int i = 0; i < 16; i++) { const char x = bass[b][i]; int n = 1; if (x == '.' || x == '-') continue; while (i + n < 16 && bass[b][i + n] == '-') n++; (void)dw_note_add(s, c, (b * 16 + i) * DW_STEP, n * DW_STEP - 4, 38 + (x > '9' ? x - 'a' + 10 : x - '0'), i ? 84 : 104); }
    again(s, 1, 1, 2); again(s, 1, 1, 3);
    static const int  r[4] = { 50, 43, 48, 45 };
    static const char *const v[4] = { "37ae", "4ahl", "47be", "47ad" };
    c = clip(s, 0, 2, 4);
    for (int b = 0; b < 4; b++) { chord(s, c, b * 16, 7, r[b], v[b], 74); chord(s, c, b * 16 + 10, 5, r[b], v[b], 58); }
    for (int i = 1; i < 5; i++) again(s, 0, 2, i);
    c = clip(s, 2, 3, 4);
    line(s, c, 74, "....7---..5-3---" "2-----..5---...." "....a---..9-5---" "7-------b---....", 72);
#if DW_TRACKS > 5
    c = clip(s, 3, 4, 4);
    for (int b = 0; b < 4; b++) chord(s, c, b * 16, 16, r[b] + 12, b == 1 ? "4a" : "37", 66);
    if (c) { for (int i = 0; i < c->n; i++) if (c->note[i].at >= 768 && c->note[i].at < 1152 && c->note[i].key == 63) c->note[i].key = 64; if (c->n) for (int i = 0; i < c->n; i++) if (c->note[i].at >= 1152 && c->note[i].key == 60) c->note[i].key = 61; }
    again(s, 3, 4, 0); again(s, 3, 4, 4);
    c = clip(s, 2, 5, 4);
    line(s, c, 74, "............3-5-" "7-----5-3-2---.." "2---..3---5---7-" "b-----9---7-----", 80);
#endif
}

static void lift(dw_song *s) /* E, one bar that never ends */
{
    static const char *const nm[5] = { "Up", "1", "2", "3", "Down" };
    s->tempo = 1320; s->nsc = 5; s->ntr = DW_TRACKS > 5 ? 6 : DW_TRACKS;
    s->g[DG_DTIME] = 3; s->g[DG_DFB] = 60; s->g[DG_RSIZE] = 60; s->g[DG_PUSH] = 40;
    track(s, 0, "Dirty beat", 100, 64);
    track(s, 1, "Acid", 80, 64); s->tr[1].p[DP_DLY] = 34;
    track(s, 2, "Rave stab", 80, 64);
    track(s, 3, "Riser", 70, 64);
#if DW_TRACKS > 5
    track(s, 4, "Chip", 92, 90); s->tr[4].p[DP_DLY] = 60;
    track(s, 5, "Live drums", 84, 40);
#endif
    for (int i = 0; i < 5; i++) { named(s->sc[i].name, sizeof s->sc[i].name, nm[i]); s->sc[i].rep = i == 2 || i == 3 ? 2 : 1; }
    dw_clip *c = clip(s, 1, 0, 1);
    hits(s, c, 36, "X...X...X...X..."); hits(s, c, 42, "o.o.o.o.o.o.o.oo");
    c = clip(s, 2, 0, 1);
    hits(s, c, 36, "X...X...X...X..."); hits(s, c, 46, "..x...x...x...x."); hits(s, c, 42, "oo.ooo.ooo.ooo.o"); hits(s, c, 39, "....X.......X...");
    again(s, 2, 0, 3); again(s, 1, 0, 4);
    static const char *const acid = "0.c-0f0.a-0.3-c-" "0.c-0f0.a-7.6-5-";
    for (int i = 0; i < 5; i++) { c = clip(s, i, 1, 4); if (c) { line(s, c, 52, acid, 86); const int was = c->n; for (int k = 0; k < was; k++) (void)dw_note_add(s, c, c->note[k].at + 768, c->note[k].len, c->note[k].key, c->note[k].vel); } sweep(c, DP_CUT, i == 0 ? 14 : i == 4 ? 70 : 30 + i * 8, i == 0 ? 40 : i == 4 ? 14 : 44 + i * 9); }
    c = clip(s, 3, 2, 4);
    if (c) for (int b = 0; b < 4; b++) { chord(s, c, b * 16 + 3, 2, 52 + (b == 3 ? 3 : 0), "037c", 96); chord(s, c, b * 16 + 6, 2, 52 + (b == 3 ? 3 : 0), "037c", 84); if (b & 1) chord(s, c, b * 16 + 12, 3, 50, "047c", 90); }
    c = clip(s, 0, 3, 4);
    if (c) (void)dw_note_add(s, c, 384, 1140, 40, 90);
#if DW_TRACKS > 5
    c = clip(s, 2, 4, 2);
    line(s, c, 76, "0..3..7..a..7..3" "0..3..7..f..c..a", 74);
    again(s, 2, 4, 3);
    c = clip(s, 3, 5, 2);
    hits(s, c, 56, "x..x..x...x..x.."); hits(s, c, 45, "..............xx..........x.x.xx");
    again(s, 3, 5, 2);
#endif
}

void dw_demo(dw_song *s, int which)
{
    dw_song_new(s);
    for (int t = 0; t < DW_TRACKS; t++) dw_track_init(s, t, DK_VA);
    named(s->name, sizeof s->name, dw_demo_en[which]);
    if (which == 0) tram(s);
    else if (which == 1) rain(s);
    else lift(s);
}

/* Four bars at 118 for the first song: its chords breathed, and a wind that
 * comes round once.  Any part of it by itself, so it is written to a card a
 * piece at a time. */
uint32_t dw_demo_wav(int16_t *to, uint32_t from, uint32_t n)
{
    enum { BAR = 44847, ALL = BAR * 4 }; /* 22 050 * 240 / 118 */
    static const float hz[4][3] = { { 440.0f, 523.25f, 659.26f }, { 440.0f, 523.25f, 698.46f }, { 392.0f, 523.25f, 659.26f }, { 392.0f, 493.88f, 587.33f } };
    static float     z[2];
    static uint32_t  r = 1;
    if (from >= ALL) return 0;
    if (n > ALL - from) n = ALL - from;
    if (from == 0) { z[0] = z[1] = 0; r = 1; }
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t at = from + i, bar = at / BAR, k = at % BAR;
        const float    t = (float)k * (1.0f / BAR), e = dw_min(1, t * 5) * dw_min(1, (1 - t) * 8);
        float          x = 0;
        for (int j = 0; j < 3; j++) {
            const uint32_t w = (uint32_t)(hz[bar][j] * 194783.0f), p = w * k; /* 2^32 / 22 050 */
            const float    ph = (float)(p >> 8) * (1.0f / 16777216.0f), sh = .6f + .4f * dw_sin1((float)k * (1.0f / 22050) * (3.1f + .7f * (float)j) + .3f * (float)j);
            x += (dw_sin1(ph) + .4f * dw_sin1(ph * 2) * sh + .16f * dw_sin1(ph * 3)) * sh;
        }
        const float all = (float)at * (1.0f / ALL), f = 2 * dw_sin1(.03f + .05f * dw_sin1(all) + .05f), v = dw_rand1(&r);
        const float hi = v - z[1] * .25f - z[0];
        z[1] += f * hi; z[0] += f * z[1]; /* a narrow noise that wanders */
        to[i] = (int16_t)(dw_clamp(x * e * .17f + z[1] * .10f, -1, 1) * 30000);
    }
    return n;
}
