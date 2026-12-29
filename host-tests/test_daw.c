/*
 * QUILT's engine, on a computer: when notes sound, what a song's file brings
 * back, whether anything clicks or goes over, and what a slow card does.
 * Built twice, the second time in the sizes of a chip without external memory.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dw.h"
#include "dw_math.h"
#include "test.h"

int ag_test_failures, ag_test_checks;

static dw_song  s, s2;
static dw      *d;
static void    *slow, *room;
static int16_t  pcm[DW_CHUNK * 2];
static dw_midi  got[20000];
static int      ngot;

static void fresh(uint32_t rate)
{
    free(d); free(slow); free(room);
    d = malloc(sizeof *d); slow = malloc(dw_slow_size(rate)); room = malloc(dw_room_size());
    dw_init(d, &s, rate, slow, room);
    ngot = 0;
}
static void turn(void)
{
    dw_midi m;
    dw_render(d, pcm);
    while (dw_midi_get(d, &m)) if (ngot < 20000) got[ngot++] = m;
}
#define CHUNKS(sec) ((int)((sec) * 44100.0 / DW_CHUNK))
static void plain(int kind) /* one track of that kind */
{
    dw_song_new(&s);
    s.ntr = 1; s.nsc = 1;
    dw_track_init(&s, 0, kind);
}
static dw_clip *clip(int sc, int t, int len) { const int k = dw_clip_new(&s, sc, t, len); return k < 0 ? NULL : &s.clip[k]; }

/* ---- arithmetic ------------------------------------------------------------------ */

static void math(void)
{
    double e[5] = { 0 };
    for (int i = 1; i < 20000; i++) {
        const float  x = (float)i * .0123f;
        const double r = fabs(dw_rcp(x) * (double)x - 1), l = fabs(dw_log2(x) - log2(x));
        const float  y = (float)(i - 10000) * .0021f, z = (float)i * .45f / 20000;
        const double p = fabs(dw_exp2(y) / exp2(y) - 1), q = fabs(dw_sin1(y) - sin(2 * M_PI * (double)y)), t = fabs(dw_tanpi(z) / tan(M_PI * (double)z) - 1);
        if (r > e[0]) e[0] = r;
        if (l > e[1]) e[1] = l;
        if (p > e[2]) e[2] = p;
        if (q > e[3]) e[3] = q;
        if (t > e[4]) e[4] = t;
    }
    AG_CHECK(e[0] < 1e-6); AG_CHECK(e[1] < 1e-4); AG_CHECK(e[2] < 2e-5); AG_CHECK(e[3] < 2e-4); AG_CHECK(e[4] < 1e-3);
}

/* ---- when things happen -------------------------------------------------------------- */

static double due(double tick, uint32_t rate) { return tick * 600.0 * rate / ((double)s.tempo * DW_PPQ); }

/* Every note of five minutes, against the arithmetic of a whole song. */
static void times(uint16_t tempo, int swing, uint32_t rate)
{
    plain(DK_MIDI);
    s.tempo = tempo; s.swing = (uint8_t)swing;
    dw_clip *c = clip(0, 0, 72 * 4); /* three quarters: it does not agree with the bar */
    for (int i = 0; i < 12; i++) (void)dw_note_add(&s, c, i * DW_STEP, 20, 40 + i, 100);
    s.sc[0].bars = 1;
    fresh(rate);
    dw_send(d, 0, DC_PLAY, 0, 0, 0);
    const int turns = (int)(rate / DW_CHUNK) * 120;
    for (int i = 0; i < turns; i++) turn();
    int n = 0;
    double worst = 0, before = 0;
    for (int i = 0; i < ngot; i++) {
        if ((got[i].st & 0xF0) != 0x90) continue;
        const int step = n % 16, bar = n / 16;      /* the scene is a bar: the clip begins anew in it */
        double at = bar * 384.0 + step * 24 + (step & 1 ? swing * .12 : 0);
        const double e = (double)got[i].frame - due(at, rate);
        if (e > worst) worst = e;
        if (e < before) before = e;
        AG_CHECK_INT(got[i].d1, 40 + step % 12);
        n++;
    }
    AG_CHECK(n > tempo * 120 / 600 * 4 - 8);
    AG_CHECK(worst < 2.6 && before > -1.1); /* frames; the swing itself is kept in 1/256 of a tick */
    AG_CHECK_INT(d->mlost, 0);
}

static void order(void) /* scenes with repeats, an empty one between, lengths of their own, the end */
{
    plain(DK_MIDI);
    s.nsc = 5; s.loop = 0;
    const int key[5] = { 50, 51, 0, 53, 54 }, rep[5] = { 2, 1, 1, 3, 1 }, len[5] = { 384, 768, 0, 384, 100 };
    for (int i = 0; i < 5; i++) { s.sc[i].rep = (uint8_t)rep[i]; if (key[i]) (void)dw_note_add(&s, clip(i, 0, len[i]), 0, 384, key[i], 100); }
    fresh(44100);
    dw_send(d, 0, DC_PLAY, 0, 1, 0);
    for (int i = 0; i < CHUNKS(60) && !d->over; i++) turn();
    AG_CHECK(d->over && !d->playing);
    static const int want[] = { 50, 0, 50, 384, 51, 768, 53, 1536, 53, 1920, 53, 2304, 54, 2688, 54, 2788, 54, 2888, 54, 2988 };
    int n = 0, down = 0;
    for (int i = 0; i < ngot; i++) {
        if ((got[i].st & 0xF0) == 0x80) { down--; continue; }
        if ((got[i].st & 0xF0) != 0x90) continue;
        down++;
        AG_CHECK(down == 1); /* one ends before the next begins */
        if (n < 10) { AG_CHECK_INT(got[i].d1, want[2 * n]); AG_CHECK(fabs(got[i].frame - due(want[2 * n + 1], 44100)) < 2.6); }
        n++;
    }
    AG_CHECK_INT(n, 10); AG_CHECK_INT(down, 0);
    AG_CHECK(fabs(got[ngot - 1].frame - due(3072, 44100)) < 2.6); /* the last end is the scene's */

    /* a scene asked for by hand begins at the next bar, or when this one is over */
    for (int bar = 0; bar < 2; bar++) {
        plain(DK_MIDI);
        s.nsc = 2;
        (void)dw_note_add(&s, clip(0, 0, 384 * 2), 0, 700, 60, 100); (void)dw_note_add(&s, clip(1, 0, 384), 0, 20, 70, 100);
        fresh(44100);
        d->atbar = bar;
        dw_send(d, 0, DC_PLAY, 0, 0, 0); turn();
        dw_send(d, 0, DC_SCENE, 1, 0, 0);
        for (int i = 0; i < CHUNKS(5); i++) turn();
        int off = -1, at = -1;
        for (int i = 0; i < ngot; i++) { if (got[i].d1 == 60 && (got[i].st & 0xF0) == 0x80 && off < 0) off = (int)got[i].frame; if (got[i].d1 == 70 && at < 0) at = (int)got[i].frame; }
        AG_CHECK(fabs(at - due(bar ? 384 : 768, 44100)) < 2.6);
        AG_CHECK(off >= 0 && off <= at);
        AG_CHECK_INT(d->scene, 1);
    }
}

static void clock_out(void)
{
    plain(DK_MIDI);
    fresh(44100);
    d->clock = 1;
    dw_send(d, 0, DC_PLAY, 0, 0, 1); /* with a bar of counting in: silent on the wire */
    for (int i = 0; i < CHUNKS(4); i++) turn();
    dw_send(d, 0, DC_STOP, 0, 0, 0); turn();
    AG_CHECK_INT(got[0].st, 0xFA); AG_CHECK(fabs(got[0].frame - due(384, 44100)) < 2.6);
    AG_CHECK_INT(got[1].st, 0xF8);
    AG_CHECK_INT(got[ngot - 1].st, 0xFC);
    int n = 0;
    for (int i = 0; i < ngot; i++) n += got[i].st == 0xF8;
    AG_CHECK(n >= 95 && n <= 97); /* two seconds at 120: 24 a quarter */
}

static void wire(void) /* what a MIDI track says of itself, and that nothing hangs */
{
    plain(DK_MIDI);
    dw_track *r = &s.tr[0];
    r->chan = 4; r->prog = 17; r->p[DP_CCV] = 33;
    dw_clip *c = clip(0, 0, 384);
    for (int i = 0; i < 4; i++) (void)dw_note_add(&s, c, i * 96, 90, 60 + i, 90);
    const int l = dw_lane_of(c, 74, 1);
    dw_lane_set(c, l, 0, 10); dw_lane_set(c, l, 8, 99);
    fresh(44100);
    turn();
    AG_CHECK_INT(ngot, 2);
    AG_CHECK(got[0].st == 0xC4 && got[0].d1 == 17); AG_CHECK(got[1].st == 0xB4 && got[1].d1 == 74 && got[1].d2 == 33);
    dw_send(d, 0, DC_PLAY, 0, 0, 0);
    for (int i = 0; i < CHUNKS(1); i++) turn();
    int cc = 0;
    for (int i = 2; i < ngot; i++) if (got[i].st == 0xB4 && got[i].d1 == 74) { AG_CHECK_INT(got[i].d2, cc ? 99 : 10); cc++; }
    AG_CHECK_INT(cc, 1);
    s.tr[0].mute = 1; /* what sounds is still let go of */
    for (int i = 0; i < CHUNKS(1); i++) turn();
    s.tr[0].mute = 0;
    dw_send(d, 0, DC_NOTE, 0, 80, 100); dw_send(d, 0, DC_PEDAL, 0, 1, 0); turn();
    dw_send(d, 0, DC_STOP, 0, 0, 0); dw_send(d, 0, DC_NOTE, 0, 80, 0); turn();
    int on[128] = { 0 }, all = 0;
    for (int i = 0; i < ngot; i++) { if (got[i].st == 0x94) on[got[i].d1]++; if (got[i].st == 0x84) on[got[i].d1] = 0; }
    for (int i = 0; i < 128; i++) all += on[i];
    AG_CHECK_INT(all, 0);
}

/* ---- the sound ------------------------------------------------------------------------- */

static int16_t *take; static int ntake;
static void record(int chunks) { free(take); take = malloc((size_t)chunks * sizeof pcm); ntake = chunks * DW_CHUNK; for (int i = 0; i < chunks; i++) { turn(); memcpy(take + i * DW_CHUNK * 2, pcm, sizeof pcm); } }
static int top(int a, int b) { int m = 0; for (int i = a * 2; i < b * 2 && i < ntake * 2; i++) if (abs(take[i]) > m) m = abs(take[i]); return m; }
/* the sharpest corner: a click is one, a low sine has none */
static int corner(int a, int b) { int m = 0; for (int i = a * 2 + 4; i < b * 2 && i < ntake * 2; i++) { const int c = abs(take[i] - 2 * take[i - 2] + take[i - 4]); if (c > m) m = c; } return m; }

static void soft(int t) /* a sine a click would stand out of */
{
    uint8_t *p = s.tr[t].p;
    p[DP_W1] = 3; p[DP_MIX] = 0; p[DP_CUT] = 80; p[DP_RES] = 0; p[DP_FENV] = 64; p[DP_AA] = 40; p[DP_AS] = 127; p[DP_AR] = 50; p[DP_VELA] = 0;
}
static void clicks(void)
{
    /* a note begins on its frame */
    plain(DK_VA);
    s.tr[0].p[DP_W1] = 1; s.tr[0].p[DP_AA] = 0; s.tr[0].p[DP_CUT] = 127;
    (void)dw_note_add(&s, clip(0, 0, 384), 100, 50, 60, 127);
    fresh(DW_RATE);
    dw_send(d, 0, DC_PLAY, 0, 0, 0);
    record(DW_RATE / DW_CHUNK);
    int first = 0;
    while (first < ntake && abs(take[first * 2]) < 3) first++;
    AG_CHECK(fabs(first - DW_B - due(100, DW_RATE)) < 12); /* the limiter looks a block ahead */

    /* a held low note under everything that moves: scenes, knobs, steals, stops */
    plain(DK_VA);
    soft(0);
    s.nsc = 2;
    for (int i = 0; i < 2; i++) (void)dw_note_add(&s, clip(i, 0, 384), 0, 384, 45 + i, 100);
    dw_clip *c = &s.clip[s.cell[1][0]];
    int      l = dw_lane_of(c, DP_VOL, 1);
    for (int i = 0; i < 16; i++) dw_lane_set(c, l, i, i & 1 ? 40 : 110);
    fresh(DW_RATE);
    dw_send(d, 0, DC_PLAY, 0, 0, 0);
    record(DW_RATE / DW_CHUNK * 3);
    const int calm = corner(DW_RATE / 2, DW_RATE), loud = top(0, ntake);
    AG_CHECK(loud > 1500);
    AG_CHECK(corner(0, ntake) < calm * 4 + 8);
    dw_send(d, 0, DC_SCENE, 1, 0, 0);
    record(DW_RATE / DW_CHUNK * 4);
    AG_CHECK(corner(0, ntake) < calm * 8 + 16);
    dw_send(d, 0, DC_STOP, 0, 0, 0);
    record(DW_RATE / DW_CHUNK * 2);
    AG_CHECK(corner(0, ntake) < calm * 5 + 8);
    AG_CHECK(top(ntake - 2000, ntake) < 4); AG_CHECK_INT(d->sounding, 0);

    /* more keys than voices: the oldest leave without a snap */
    plain(DK_VA);
    soft(0);
    fresh(DW_RATE);
    for (int i = 0; i < 60; i++) { dw_send(d, 0, DC_NOTE, 0, 30 + i % 12, 100); if (i % 12 == 11) for (int k = 0; k < 12; k++) dw_send(d, 0, DC_NOTE, 0, 30 + k, 0); record(4); AG_CHECK(corner(0, ntake) < 900); AG_CHECK(d->sounding <= DW_VOICES); }
    AG_CHECK_INT(d->dropped, 0);
    dw_send(d, 0, DC_QUIET, 0, 0, 0);
    record(DW_RATE / DW_CHUNK * 2);
    AG_CHECK_INT(d->sounding, 0);

    /* one voice, legato: keys back and forth */
    plain(DK_VA);
    soft(0);
    s.tr[0].p[DP_MODE] = 2; s.tr[0].p[DP_GLIDE] = 40;
    fresh(DW_RATE);
    dw_send(d, 0, DC_NOTE, 0, 40, 100); record(40);
    dw_send(d, 0, DC_NOTE, 0, 47, 100); record(40);
    AG_CHECK_INT(d->sounding, 1);
    dw_send(d, 0, DC_NOTE, 0, 47, 0); record(200);
    AG_CHECK_INT(d->sounding, 1); AG_CHECK(fabs(d->v[0].k - 40) < .1);
    dw_send(d, 0, DC_NOTE, 0, 40, 0); record(DW_RATE / DW_CHUNK);
    AG_CHECK_INT(d->sounding, 0);

    /* the pedal */
    plain(DK_VA);
    fresh(DW_RATE);
    dw_send(d, 0, DC_PEDAL, 0, 1, 0); dw_send(d, 0, DC_NOTE, 0, 60, 90); turn(); dw_send(d, 0, DC_NOTE, 0, 60, 0); record(DW_RATE / DW_CHUNK);
    AG_CHECK_INT(d->sounding, 1);
    dw_send(d, 0, DC_PEDAL, 0, 0, 0); record(DW_RATE / DW_CHUNK * 2);
    AG_CHECK_INT(d->sounding, 0);
}

static void waves(void) /* in tune, and what is mirrored back stays low */
{
    for (int w = 0; w < 4; w++) {
        plain(DK_VA);
        uint8_t *p = s.tr[0].p;
        p[DP_W1] = (uint8_t)w; p[DP_MIX] = 0; p[DP_CUT] = 127; p[DP_RES] = 0; p[DP_FENV] = 64; p[DP_AS] = 127; p[DP_KEYT] = 0; p[DP_FTYPE] = 1;
        fresh(DW_RATE);
        dw_send(d, 0, DC_NOTE, 0, 69, 100);
        record(DW_RATE / DW_CHUNK);
        int n = 0;
        float a = 0, b = 0; /* its turns, counted behind a dull filter */
        for (int i = DW_RATE / 4; i < ntake; i++) { a += ((float)take[i * 2] - a) * .05f; const float was = b; b += (a - b) * .05f; if (i > DW_RATE / 2 && was < 0 && b >= 0) n++; }
        AG_CHECK(abs(n - 440 * (ntake - DW_RATE / 2) / DW_RATE) <= 2);
    }
    /* a saw of 2 kHz: loudness between its harmonics */
    plain(DK_VA);
    uint8_t *p = s.tr[0].p;
    p[DP_W1] = 0; p[DP_MIX] = 0; p[DP_CUT] = 127; p[DP_FTYPE] = 1; p[DP_RES] = 0; p[DP_FENV] = 64; p[DP_AS] = 127; p[DP_KEYT] = 0;
    fresh(DW_RATE);
    dw_send(d, 0, DC_NOTE, 0, 96, 100);
    record(DW_RATE / DW_CHUNK);
    double at[2] = { 0 };
    for (int q = 0; q < 2; q++) { double re = 0, im = 0; const double f = 2093.0 * (q ? 1.37 : 1); for (int i = ntake - 8192; i < ntake; i++) { const double h = .5 - .5 * cos(2 * M_PI * (i - ntake + 8192) / 8192), x = take[i * 2] * h; re += x * cos(2 * M_PI * f * i / DW_RATE); im += x * sin(2 * M_PI * f * i / DW_RATE); } at[q] = sqrt(re * re + im * im); }
    AG_CHECK(20 * log10(at[1] / at[0]) < -45);
}

static void demos(void) /* everything at once: nothing over, nothing broken, no voice left */
{
    static dw_inst  in[DW_FACTORY];
    static int16_t *m[DW_FACTORY];
    for (int k = 0; k < DW_DEMOS; k++) {
        dw_demo(&s, k);
        memcpy(&s2, &s, sizeof s);
        AG_CHECK_INT(dw_song_ok(&s2), 0);
        s.loop = 0;
        fresh(DW_RATE);
        for (int t = 0; t < s.ntr; t++) if (s.tr[t].kind == DK_PCM) {
            const int w = s.tr[t].inst[1] - '0';
            if (!m[w]) { m[w] = malloc(dw_factory_frames(w) * 2); dw_factory_make(w, &in[w], m[w], DW_RATE); }
            d->t[t].inst = &in[w];
        }
        dw_send(d, 0, DC_PLAY, 0, 1, 0);
        int over = 0, i = 0, most = 0;
        double sum = 0;
        for (; i < 200 * DW_RATE / DW_CHUNK && !d->over; i++) { turn(); for (int q = 0; q < DW_CHUNK * 2; q++) { over += abs(pcm[q]) > 31000; sum += (double)pcm[q] * pcm[q]; } if (d->sounding > most) most = d->sounding; }
        AG_CHECK(d->over);
        AG_CHECK_INT(over, 0);
        const double db = 10 * log10(sum / (2.0 * i * DW_CHUNK) / 1073741824.0);
        AG_CHECK(db > -30 && db < -6);
#ifdef DW_SMALL
        AG_CHECK(d->dropped < 100); /* ten voices for all of it */
#else
        AG_CHECK_INT(d->dropped, 0);
#endif
        for (i = 0; i < 12 * DW_RATE / DW_CHUNK; i++) turn();
        AG_CHECK_INT(d->sounding, 0);
        int rest = 0;
        for (int q = 0; q < DW_CHUNK * 2; q++) if (abs(pcm[q]) > rest) rest = abs(pcm[q]);
        AG_CHECK(rest < 200);
    }
    for (int w = 0; w < DW_FACTORY; w++) { /* a loop whose seam does not step */
        if (!m[w]) { m[w] = malloc(dw_factory_frames(w) * 2); dw_factory_make(w, &in[w], m[w], DW_RATE); }
        for (int z = 0; z < in[w].n; z++) {
            const dw_zone *q = &in[w].z[z];
            AG_CHECK(q->d >= m[w] && q->d + q->n <= m[w] + dw_factory_frames(w));
            if (!(q->flags & DZ_LOOP)) continue;
            int seam = abs((q->d[q->l1 - 1] - q->d[q->l1 - 2]) - (q->d[q->l0] - q->d[q->l1 - 1])), usual = 0;
            for (uint32_t i = q->l0 + 2; i < q->l1; i++) { const int c = abs(q->d[i] - 2 * q->d[i - 1] + q->d[i - 2]); if (c > usual) usual = c; }
            AG_CHECK(seam <= usual + 4);
        }
    }
}

static void loudest(void) /* as loud as it can be made */
{
    plain(DK_VA);
    s.g[DG_VOL] = 127; s.g[DG_PUSH] = 127; s.g[DG_DFB] = 127;
    for (int i = DP_VOL; i <= DP_REV; i++) if (i != DP_PAN) s.tr[0].p[i] = 127;
    s.tr[0].p[DP_RES] = 127; s.tr[0].p[DP_SUB] = 127; s.tr[0].p[DP_NOISE] = 127;
    fresh(DW_RATE);
    for (int fx = 0; fx < DF_N; fx++) {
        s.tr[0].p[DP_FX] = (uint8_t)fx; s.tr[0].p[DP_FXA] = 127;
        for (int i = 0; i < 8; i++) dw_send(d, 0, DC_NOTE, 0, 30 + i * 7, 127);
        int most = 0;
        for (int i = 0; i < DW_RATE / DW_CHUNK; i++) { turn(); for (int q = 0; q < DW_CHUNK * 2; q++) if (abs(pcm[q]) > most) most = abs(pcm[q]); }
        AG_CHECK(most > 10000 && most <= 30900);
        dw_send(d, 0, DC_QUIET, 0, 0, 0);
    }
}

#ifndef DW_SMALL
static void now_help(void *a) { dw_help(a); }
static void never(void *a) { (void)a; }
static void rest(void) {}
static void pairs(void) /* two threads make what one does */
{
    static int16_t one[172 * 6][DW_CHUNK * 2];
    for (int how = 0; how < 3; how++) {
        dw_demo(&s, 2);
        for (int t = 0; t < s.ntr; t++) if (s.tr[t].kind == DK_PCM) s.tr[t].kind = DK_VA;
        fresh(DW_RATE);
        if (how) dw_pair(d, how == 1 ? now_help : never, d, rest, NULL);
        dw_send(d, 0, DC_PLAY, 2, 1, 0);
        int worst = 0;
        for (int i = 0; i < 172 * 6; i++) { turn(); if (!how) memcpy(one[i], pcm, sizeof pcm); else for (int q = 0; q < DW_CHUNK * 2; q++) if (abs(pcm[q] - one[i][q]) > worst) worst = abs(pcm[q] - one[i][q]); }
        AG_CHECK(worst <= 2);
    }
}
#endif

/* ---- files -------------------------------------------------------------------------------- */

typedef struct { uint8_t *b; int n, cap, full; } mem;
static int     mput(void *a, const void *b, int n) { mem *m = a; if (m->full && m->n + n > m->full) return 0; if (m->n + n > m->cap) { m->cap = (m->n + n) * 2; m->b = realloc(m->b, (size_t)m->cap); } memcpy(m->b + m->n, b, (size_t)n); m->n += n; return 1; }
static int32_t mget(void *a, uint32_t at, void *to, int32_t n) { mem *m = a; if (at >= (uint32_t)m->n) return 0; if (n > m->n - (int)at) n = m->n - (int)at; memcpy(to, m->b + at, (size_t)n); return n; }

static int alike(const dw_song *a, const dw_song *b)
{
    if (strcmp(a->name, b->name) || a->tempo != b->tempo || a->num != b->num || a->den != b->den || a->swing != b->swing || a->loop != b->loop || a->ntr != b->ntr || a->nsc != b->nsc || memcmp(a->g, b->g, sizeof a->g) || memcmp(a->file, b->file, sizeof a->file)) return 0;
    if (memcmp(a->tr, b->tr, sizeof a->tr[0] * a->ntr) || memcmp(a->sc, b->sc, sizeof a->sc[0] * a->nsc)) return 0;
    for (int i = 0; i < a->nsc; i++) for (int t = 0; t < a->ntr; t++) {
        const int p = a->cell[i][t], q = b->cell[i][t];
        if ((p < DW_CLIPS) != (q < DW_CLIPS)) return 0;
        if (p >= DW_CLIPS) continue;
        const dw_clip *x = &a->clip[p], *y = &b->clip[q];
        if (x->n != y->n || x->len != y->len || x->nreg != y->nreg || memcmp(x->note, y->note, x->n * sizeof x->note[0]) || memcmp(x->reg, y->reg, x->nreg * sizeof x->reg[0])) return 0;
        for (int l = 0; l < DW_LANES; l++) if (x->lane_of[l] != DW_NONE) { int k = 0; while (k < DW_LANES && y->lane_of[k] != x->lane_of[l]) k++; if (k == DW_LANES || memcmp(x->lane[l], y->lane[k], DW_STEPS)) return 0; }
    }
    return 1;
}
static void files(void)
{
    mem m = { 0 };
    const dw_sink k = { mput, &m };
    const dw_src  f = { mget, &m };
    for (int i = 0; i < DW_DEMOS; i++) {
        dw_demo(&s, i);
        m.n = 0;
        AG_CHECK(dw_song_write(&s, &k));
        AG_CHECK_INT(dw_song_read(&s2, &f), 1);
        AG_CHECK(alike(&s, &s2));
    }
    /* cut anywhere, spoiled anywhere: never taken for whole, never beyond the edges */
    const int all = m.n;
    uint32_t  r = 99;
    for (int i = 0; i < 300; i++) {
        m.n = (int)(dw_rand(&r) % (uint32_t)(all - 1));
        AG_CHECK(dw_song_read(&s2, &f) <= 0);
        AG_CHECK_INT(dw_song_ok(&s2), 0);
    }
    m.n = all;
    for (int i = 0; i < 300; i++) {
        const int at = (int)(dw_rand(&r) % (uint32_t)all); const uint8_t was = m.b[at];
        m.b[at] = (uint8_t)dw_rand(&r);
        if (m.b[at] != was) AG_CHECK(dw_song_read(&s2, &f) <= 0);
        AG_CHECK_INT(dw_song_ok(&s2), 0);
        m.b[at] = was;
    }
    m.n = 0; m.full = 5000;
    AG_CHECK(!dw_song_write(&s, &k)); /* a card that is full */
    m.full = 0;

    /* .mid there and back: the same notes at the same places */
    dw_demo(&s, 1);
    m.n = 0;
    AG_CHECK(dw_smf_write(&s, &k));
    dw_smf_told told;
    AG_CHECK(dw_smf_read(&s2, &f, (uint32_t)m.n, &told));
    int want = 0;
    for (int i = 0; i < s.nsc; i++) for (int t = 0; t < s.ntr; t++) if (s.cell[i][t] < DW_CLIPS) { const dw_clip *c = &s.clip[s.cell[i][t]]; for (int lap = 0; lap < dw_scene_len(&s, i); lap += c->len) for (int q = 0; q < c->n; q++) want += lap + c->note[q].at < dw_scene_len(&s, i) ? s.sc[i].rep : 0; }
    AG_CHECK_INT(told.notes + told.lost, want);
#ifndef DW_SMALL
    AG_CHECK_INT(told.lost, 0);
    AG_CHECK(s2.tempo >= s.tempo - 1 && s2.tempo <= s.tempo + 1);
    AG_CHECK_INT(s2.ntr, s.ntr);
    AG_CHECK_INT(told.bars, 28);
#endif
    const int mid = m.n;
    for (int i = 0; i < 400; i++) { const int at = (int)(dw_rand(&r) % (uint32_t)mid); const uint8_t was = m.b[at]; m.b[at] = (uint8_t)dw_rand(&r); if (i & 1) m.n = mid - (int)(dw_rand(&r) % (uint32_t)mid); if (dw_smf_read(&s2, &f, (uint32_t)m.n, &told)) AG_CHECK_INT(dw_song_ok(&s2), 0); m.b[at] = was; m.n = mid; }
    free(m.b);
}

static dw_sfz  z_[8]; static int nz;
static void one(void *a, const dw_sfz *z) { (void)a; if (nz < 8) z_[nz++] = *z; }
static void sfz(void)
{
    static const char t[] = "// a piano\r\n<control> default_path=Samples/\n<global> ampeg_release=0.5 volume=-3\n<group> lovel=0 hivel=63\n<region> sample=My Piano C3.wav lokey=c3 hikey=e3 pitch_keycenter=c3\n<region> sample=B.wav key=f#4 tune=-12 loop_mode=loop_continuous loop_start=10 loop_end=2000\n<group> lovel=64 group=1 off_by=1\n<region>\nsample=hat.wav\nkey=42 loop_mode=one_shot pan=-50.5 unknown_word=7\n";
    mem m = { (uint8_t *)t, sizeof t - 1, 0, 0 };
    const dw_src f = { mget, &m };
    nz = 0;
    AG_CHECK_INT(dw_sfz_read(&f, one, NULL), 3);
    AG_CHECK_STR(z_[0].sample, "Samples\\My Piano C3.wav");
    AG_CHECK(z_[0].lo == 48 && z_[0].hi == 52 && z_[0].root == 48 && z_[0].vhi == 63 && fabsf(z_[0].release - .5f) < 1e-5f && z_[0].volume == -3);
    AG_CHECK(z_[1].root == 66 && z_[1].lo == 66 && z_[1].tune == -12 && z_[1].loop && z_[1].l0 == 10 && z_[1].l1 == 2000);
    AG_CHECK_STR(z_[2].sample, "Samples\\hat.wav");
    AG_CHECK(z_[2].vlo == 64 && z_[2].vhi == 127 && z_[2].once && z_[2].group == 1 && z_[2].off_by == 1 && fabsf(z_[2].pan + 50.5f) < .01f);
}

/* ---- audio from a card -------------------------------------------------------------------------- */

#ifndef DW_SMALL
static mem wavm;
static void put_wav(uint32_t frames, uint32_t rate, int ch, int bits)
{
    uint8_t h[44];
    wavm.n = 0;
    dw_wav_head(h, frames, rate, ch);
    h[34] = (uint8_t)bits; h[32] = (uint8_t)(ch * bits / 8);
    const uint32_t n = frames * (uint32_t)(ch * bits / 8);
    for (int i = 0; i < 4; i++) h[40 + i] = (uint8_t)(n >> 8 * i);
    (void)mput(&wavm, h, 44);
    for (uint32_t i = 0; i < frames; i++) for (int c = 0; c < ch; c++) {
        const double x = .5 * sin(2 * M_PI * 220.0 * i / rate) * (c ? .5 : 1);
        const int32_t v = (int32_t)(x * 2147483000.0);
        const uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
        if (bits == 8) { const uint8_t u = (uint8_t)((v >> 24) + 128); (void)mput(&wavm, &u, 1); }
        else (void)mput(&wavm, b + 4 - bits / 8, bits / 8);
    }
}
static void audio(void)
{
    static dw_head   h[1];
    static dw_stream st[2];
    static int16_t   head[DW_HEAD * 2], ring[2][32768 * 2];
    static uint8_t   tmp[4096];
    const dw_src     f = { mget, &wavm };
    dw_wav           w;
    static const int bits[4] = { 8, 16, 24, 32 };
    for (int i = 0; i < 4; i++) for (int ch = 1; ch <= 2; ch++) {
        int16_t b[64];
        put_wav(1000, 48000, ch, bits[i]);
        AG_CHECK(dw_wav_open(&w, &f) && w.frames == 1000 && w.ch == ch && w.rate == 48000);
        AG_CHECK_INT(dw_wav_read(&w, &f, 990, b, 32, 2, tmp, sizeof tmp), 10);
        AG_CHECK_INT(dw_wav_read(&w, &f, 100, b, 32, 2, tmp, sizeof tmp), 32);
        for (int k = 0; k < 32; k++) AG_CHECK(fabs(b[2 * k] - 16383 * sin(2 * M_PI * 220 * (100 + k) / 48000)) < (i ? 3 : 260) && fabs(b[2 * k + 1] - (ch == 2 ? .5 : 1) * b[2 * k]) < (i ? 3 : 300));
    }
    /* 10 s of two sides at 48 kHz, a piece of it in a clip that goes round; the
     * card answers at once, then with pauses, then not at all, then not for a second and
     * after that as the program asks it: once in a turn, which is more frames than
     * may be missed - it has to catch up and not be too late again every time */
    put_wav(480000, 48000, 2, 16);
    AG_CHECK(dw_wav_open(&w, &f));
    for (int how = 0; how < 4; how++) {
        plain(DK_AUDIO);
        s.tempo = 1200;
        s.tr[0].p[DP_VOL] = 100;
        dw_clip *c = clip(0, 0, 384 * 2); /* four seconds */
        c->nreg = 2;
        c->reg[0] = (dw_region){ 0, 576, 1000, 0, 100, 0, 0 };
        c->reg[1] = (dw_region){ 672, 0, 1000, 0, 100, 0, 0 };
        fresh(44100);
        AG_CHECK_INT(dw_wav_read(&w, &f, 1000, head, DW_HEAD, 2, tmp, sizeof tmp), DW_HEAD);
        h[0] = (dw_head){ head, 1000, DW_HEAD, 1, 0, 1 };
        d->head = h; d->nhead = 1;
        d->fstep[0] = (uint32_t)(48000.0 / 44100 * 65536 + .5); d->fend[0] = w.frames; d->fch[0] = 2;
        for (int k = 0; k < 2; k++) { memset(&st[k], 0, sizeof st[k]); st[k].ring = ring[k]; st[k].cap = 32768; d->t[0].st[k] = &st[k]; }
        dw_send(d, 0, DC_PLAY, 0, 0, 0);
        const int n = 44100 * 9 / DW_CHUNK;
        free(take); take = malloc((size_t)n * sizeof pcm); ntake = n * DW_CHUNK;
        for (int i = 0; i < n; i++) {
            uint32_t file, from, m; int16_t *to;
            if (how == 0 || (how == 1 && i % 50 == 49)) for (int k = 0; k < 2; k++) while (dw_stream_wants(&st[k], &file, &from, &m, &to)) { const int32_t g = dw_wav_read(&w, &f, from, to, (int32_t)m, 2, tmp, sizeof tmp); if (g <= 0) break; dw_stream_got(&st[k], (uint32_t)g); }
            if (how == 3 && (i < 44100 / 4 / DW_CHUNK || i > 44100 * 3 / 2 / DW_CHUNK)) for (int k = 0; k < 2; k++) if (dw_stream_wants(&st[k], &file, &from, &m, &to)) { const int32_t g = dw_wav_read(&w, &f, from, to, (int32_t)m, 2, tmp, sizeof tmp); if (g > 0) dw_stream_got(&st[k], (uint32_t)g); }
            turn();
            memcpy(take + i * DW_CHUNK * 2, pcm, sizeof pcm);
        }
        if (how < 2) {
            AG_CHECK_INT(d->starved, 0);
            const int t0 = 22050, calm = corner(t0, t0 + 4000);
            AG_CHECK(top(t0, t0 + 4000) > 4000);
            AG_CHECK(corner(0, ntake) < calm + 16384 / DW_B); /* the seam of head and stream, the ends, the next round: no sharper than a straight fade of DW_B frames */
            AG_CHECK(top(44100 * 3 + 9000, 44100 * 7 / 2 - 400) < 60);
            AG_CHECK(top(44100 * 7 / 2 + 2000, 44100 * 4 - 800) > 4000);
            /* and its place in the file is the one the clock says: against the sine itself */
            double e = 0, a = 0;
            for (int i = 0; i < 2000; i++) { const double at = 44100 * 2.0 + i; const double x = sin(2 * M_PI * 220 * (at / 44100 + 1000 / 48000.0)); a += take[2 * ((int)at + DW_B)] * x; e += take[2 * ((int)at + DW_B)] * (double)take[2 * ((int)at + DW_B)]; }
            AG_CHECK(a / sqrt(e * 1000) > .995);
        } else if (how == 3) {
            AG_CHECK(d->starved > 4000 && d->starved < 44100 * 3 / 2);
            AG_CHECK(top(44100 * 2, 44100 * 5 / 2) > 4000); /* it is heard again */
        } else {
            AG_CHECK(d->starved > 44100); /* counted, and the head was heard */
            AG_CHECK(top(4000, 12000) > 4000); AG_CHECK(top(30000, 40000) < 60);
        }
    }
}
#endif

/* ---- hands ------------------------------------------------------------------------------------------- */

static void hands(void)
{
    static dw_undo u;
    memset(&u, 0, sizeof u);
    plain(DK_MIDI);
    dw_clip *c = clip(0, 0, 384);
    fresh(44100);
    d->rec = 1; d->late = 0;
    dw_send(d, 0, DC_PLAY, 0, 0, 0);
    const int bar = (int)(due(384, 44100) / DW_CHUNK);
    int q = 0;
    for (int i = 0; i < bar * 3; i++) {
        if (i == bar / 4 + 3) dw_send(d, 1, DC_NOTE, 0, 60, 77);
        if (i == bar / 2) dw_send(d, 1, DC_NOTE, 0, 60, 0);
        if (i == bar - 2) dw_send(d, 1, DC_NOTE, 0, 62, 90); /* a little early for the next round */
        if (i == bar + 20) dw_send(d, 1, DC_NOTE, 0, 62, 0);
        turn();
        q += dw_rec_take(d, &u, DW_STEP);
    }
    AG_CHECK_INT(q, 2); AG_CHECK_INT(c->n, 2);
    AG_CHECK(c->note[0].key == 62 && c->note[0].at == 0 && c->note[1].key == 60 && c->note[1].at == 96 && (c->note[1].vel & 127) == 77 && c->note[1].len == 96);
    int n60 = 0;
    for (int i = 0; i < ngot; i++) n60 += got[i].st == 0x90 && got[i].d1 == 60;
    AG_CHECK_INT(n60, 3); /* by hand, and then in the two rounds that came after */
    AG_CHECK(dw_undo_step(&u, &s, 0)); AG_CHECK_INT(c->n, 0);
    AG_CHECK(dw_undo_step(&u, &s, 1)); AG_CHECK_INT(c->n, 2);
    AG_CHECK(!dw_undo_step(&u, &s, 1));

    /* a knob turned while it records becomes a lane, and the lane turns it */
    plain(DK_VA);
    c = clip(0, 0, 384);
    fresh(44100);
    d->rec = 1;
    dw_send(d, 0, DC_PLAY, 0, 0, 0);
    for (int i = 0; i < bar; i++) { if (i == bar / 2 + 3) dw_send(d, 0, DC_KNOB, 0, DP_CUT, 33); turn(); (void)dw_rec_take(d, &u, 1); }
    const int l = dw_lane_of(c, DP_CUT, 0);
    AG_CHECK(l == 0 && c->lane[0][8] == 33);
    for (int i = 0; i < bar * 3 / 4; i++) turn();
    AG_CHECK_INT(d->t[0].p[DP_CUT], 33);
    dw_send(d, 0, DC_STOP, 0, 0, 0); turn();
    AG_CHECK_INT(d->t[0].p[DP_CUT], s.tr[0].p[DP_CUT]);
}

static void edits(void)
{
    static dw_undo u;
    plain(DK_VA);
    dw_clip *c = clip(0, 0, 384);
    uint32_t r = 5;
    for (int i = 0; i < 3000; i++) {
        const int x = (int)(dw_rand(&r) % 384), k = (int)(dw_rand(&r) % 128);
        switch (dw_rand(&r) % 7) {
        case 0: case 1: (void)dw_note_add(&s, c, x, 1 + x / 3, k, 1 + k % 127); break;
        case 2: dw_note_del(c, c->n ? x % c->n : 0); break;
        case 3: (void)dw_note_move(c, c->n ? x % c->n : 0, (x * 7) % 384, k); break;
        case 4: dw_quantize(c, 24, k); break;
        case 5: dw_transpose(c, k % 25 - 12); break;
        default: dw_clip_len(c, i % 100 == 0 ? 768 : 384); break;
        }
        int bad = c->n > DW_NOTES;
        for (int q = 1; q < c->n; q++) bad |= c->note[q].at < c->note[q - 1].at || (c->note[q].at == c->note[q - 1].at && c->note[q].key <= c->note[q - 1].key);
        AG_CHECK(!bad);
        if (c->n > DW_NOTES * 3 / 4) c->n = 0;
    }
    /* longer: what was there goes on */
    c->n = 0; c->len = 96;
    (void)dw_note_add(&s, c, 0, 10, 60, 100); (void)dw_note_add(&s, c, 48, 10, 61, 100);
    dw_clip_len(c, 288);
    AG_CHECK_INT(c->n, 6); AG_CHECK(c->note[5].at == 240 && c->note[5].key == 61);
    AG_CHECK_INT(dw_note_find(c, 245, 61), 5); AG_CHECK_INT(dw_note_find(c, 251, 61), -1);

    /* the table: a scene deleted, others made after it, and all the way back */
    dw_demo(&s, 1);
    memcpy(&s2, &s, sizeof s);
    memset(&u, 0, sizeof u);
    dw_mark(&u, &s, DW_NONE); dw_scene_del(&s, 1);
    AG_CHECK_INT(s.nsc, s2.nsc - 1);
#ifndef DW_SMALL
    dw_mark(&u, &s, DW_NONE); dw_scene_dup(&s, 0);
    AG_CHECK(alike(&s, &s)); AG_CHECK_INT(dw_song_ok(&s), 0);
#endif
    const int k = dw_clip_next(&s);
    dw_mark(&u, &s, k);
    AG_CHECK_INT(s.cell[s.nsc - 1][3], DW_NONE);
    AG_CHECK_INT(dw_clip_new(&s, s.nsc - 1, 3, 384), k);
    while (dw_undo_step(&u, &s, 0)) {}
    AG_CHECK(alike(&s, &s2)); AG_CHECK_INT(dw_song_ok(&s), 0);
    const int t = s.ntr;
    dw_track_del(&s, 1);
    AG_CHECK_INT(s.ntr, t - 1); AG_CHECK_INT(dw_song_ok(&s), 0);
}

/* what is left out that others have time: fewer voices, the room fades and comes back, and nothing jumps */
static void thins(void)
{
    plain(DK_VA);
    s.tr[0].p[DP_REV] = 127; s.tr[0].p[DP_AA] = 60; s.tr[0].p[DP_AS] = 127;
    dw_clip *c = clip(0, 0, 384);
    for (int i = 0; i < 12; i++) (void)dw_note_add(&s, c, 0, 380, 48 + i, 60);
    s.sc[0].rep = 1;
    fresh(44100);
    (void)dw_send(d, 0, DC_PLAY, 0, 1, 0);
    int over = 0, all = 0, jump = 0, was = 0;
    for (int i = 0; i < CHUNKS(9); i++) {
        d->thin = i > CHUNKS(1) && i < CHUNKS(6) ? 4 : 0;
        turn();
        if (i == CHUNKS(1.9)) AG_CHECK(d->rmix == 0);
        if (i > CHUNKS(2.3) && i < CHUNKS(6)) { int n = 0; for (int k = 0; k < DW_VOICES; k++) n += d->v[k].on == 1 || d->v[k].on == 2; all++; over += n > 4; }
        for (int k = 0; k < DW_CHUNK * 2; k += 2) { const int j = abs(pcm[k] - was); if (j > jump) jump = j; was = pcm[k]; }
    }
    AG_CHECK(d->rmix > .99f);
    AG_CHECK(all > 100 && over < all / 5); /* twelve begin at once every two seconds, and one goes a turn */
    AG_CHECK(jump < 9000);
    printf("thins: more than four voices in %d turns of %d, the greatest step %d\n", over, all, jump);
}

int main(void)
{
    math();
    times(1200, 0, 44100); times(1173, 66, 44100); times(3000, 100, 22050); times(200, 0, 48000);
    order(); clock_out(); wire();
    clicks(); waves(); loudest(); demos();
    files(); sfz(); hands(); edits(); thins();
#ifndef DW_SMALL
    pairs(); audio();
#endif
    printf("daw: %d checks, %d failed; the engine %u B, a song %u, undo %u, room %u, echo and effects %u\n", ag_test_checks, ag_test_failures, (unsigned)sizeof(dw), (unsigned)sizeof(dw_song), (unsigned)sizeof(dw_undo), (unsigned)dw_room_size(), (unsigned)dw_slow_size(DW_RATE));
    return ag_test_failures != 0;
}
