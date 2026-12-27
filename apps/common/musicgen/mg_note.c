/*
 * MUSICGEN - the instrument, the part that runs once a note or once a piece:
 * the sounds' tables, setting up, the queue, choosing a voice.  It is apart
 * from mg_synth.c because that file has to fit the 32 KB a program may have in
 * the chip's fast memory.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#define MG_PRESET_DATA 1
#ifdef MG_SMALL
#define MGV_FAR __attribute__((section(".cold_rodata.va"), aligned(4)))
#endif
#include "mg_synth_i.h"

/* the last column of the General MIDI stand-ins was set by measuring each
 * against the browser version's sound at the same key (host/levels.mjs) */
static const patch k_patch[MGS_NPATCH] = {
    [MGS_ACIDSAW] = { SAW, 1, .q = .82f, .a = .002f, .d = 2.5f, .r = .02f, .gain = .5f },
    [MGS_ACIDSQ] = { SQ, 1, .q = .8f, .a = .002f, .d = 2.5f, .r = .02f, .gain = .45f },
    [MGS_ANABASS] = { SAW, 2, .det = 7, .sub = .5f, .fc = 380, .env = 2.2f, .fd = .22f, .fs = .15f, .q = .25f, .a = .003f, .d = 1.2f, .s = .7f, .r = .06f, .gain = .34f },
    [MGS_SUPERSAW] = { SAW, 5, .det = 13, .wide = .8f, .fc = 2400, .env = .6f, .fd = .8f, .fs = .5f, .q = .05f, .a = .12f, .d = 1, .s = .85f, .r = .7f, .gain = .15f },
    [MGS_PLUCK] = { SAW, 2, .det = 6, .wide = .2f, .fc = 700, .env = 2.6f, .fd = .16f, .q = .2f, .a = .002f, .d = .5f, .r = .18f, .gain = .3f },
    [MGS_LEAD] = { SAW, 2, .det = 9, .fc = 2100, .env = .8f, .fd = .4f, .fs = .5f, .q = .15f, .a = .012f, .d = .6f, .s = .8f, .r = .2f, .gain = .24f },
    [MGS_SUBB] = { SIN, 1, .fc = 900, .a = .008f, .d = 2, .s = .85f, .r = .08f, .gain = .5f },
    [MGS_DRONE] = { SAW, 4, .det = 9, .sub = .4f, .fc = 210, .env = .5f, .fd = 6, .fs = .6f, .q = .22f, .a = 2.4f, .d = 6, .s = .85f, .r = 3.5f, .lfo = .55f, .lfohz = .09f, .gain = .22f },
    [MGS_WIND] = { NOISE, 1, .fc = 420, .q = .74f, .a = 2.6f, .d = 5, .s = .8f, .r = 3.2f, .lfo = 1.1f, .lfohz = .13f, .gain = .62f },
    [MGS_CRACKLE] = { CRACK, 1, .fc = 2300, .a = .5f, .d = 1, .s = 1, .r = .5f, .gain = .5f },
    [MGS_WHALE] = { ORG, 1, .fc = 1300, .a = 1.6f, .d = 3.5f, .s = .1f, .r = 1.5f, .lfo = .3f, .lfohz = .4f, .gain = .1104f },
    [MGS_REVERSE] = { NOISE, 1, .fc = 4500, .q = .1f, .a = 1, .d = 1, .s = 1, .r = .12f, .gain = .4093f },
    [MGS_REVMETAL] = { NOISE, 1, .fc = 380, .q = .9f, .a = 1, .d = 1, .s = 1, .r = .12f, .gain = .3177f },
    [MGS_SWELL] = { NOISE, 1, .fc = 4500, .q = .1f, .a = 1, .d = 1, .s = 1, .r = .12f, .gain = .4093f },
    [MGS_CHIPSWELL] = { NOISE, 1, .fc = 6000, .a = 1, .d = 1, .s = 1, .r = .05f, .gain = .3f },
    /* a game console's voices: pulses of three widths and a stepped triangle, no filter to speak of */
    [MGS_CHIPLEAD] = { PULSE, 1, .pw = .5f, .fc = 9500, .a = .002f, .d = .5f, .s = .75f, .r = .03f, .gain = .15f },
    [MGS_CHIPARP] = { PULSE, 1, .pw = .25f, .fc = 9500, .a = .001f, .d = .5f, .s = .1f, .r = .02f, .gain = .2f },
    [MGS_CHIPCHORD] = { PULSE, 1, .pw = .125f, .fc = 9500, .a = .001f, .d = 1, .s = .8f, .r = .01f, .gain = .15f },
    [MGS_CHIPBELL] = { PULSE, 1, .pw = .5f, .fc = 9500, .a = .001f, .d = .9f, .r = .05f, .gain = .16f },
    [MGS_CHIPBASS] = { STEPS, 1, .fc = 9500, .a = .001f, .d = 1, .s = 1, .r = .012f, .gain = .5f },
    [MGS_ORGAN] = { ORG, 1, .fc = 3500, .a = .004f, .d = 1, .s = .9f, .r = .06f, .gain = .1169f },
    [MGS_CRYSTAL] = { SIN, 1, .fc = 5000, .a = .006f, .d = 2.6f, .r = 1, .fmr = 3.5f, .fmi = 1.4f, .fmd = .5f, .gain = .1428f },
    [MGS_EPIANO] = { SIN, 1, .fc = 3500, .a = .003f, .d = 2.8f, .r = .3f, .fmr = 1, .fmi = 1.5f, .fmd = .5f, .gain = .1611f },
    [MGS_PIANO] = { SAW, 2, .det = 2, .fc = 700, .env = 2.2f, .fd = .35f, .a = .002f, .d = 2.4f, .r = .2f, .gain = .1593f },
    [MGS_VIBES] = { SIN, 1, .fc = 5000, .a = .002f, .d = 2, .r = .5f, .fmr = 4, .fmi = .9f, .fmd = .12f, .gain = .2124f },
    [MGS_CHOIR] = { SAW, 3, .det = 14, .wide = .5f, .fc = 750, .q = .3f, .a = .25f, .d = 2, .s = .9f, .r = .6f, .lfo = .15f, .lfohz = .3f, .gain = .08434f },
    [MGS_DIST] = { SQ, 2, .det = 5, .fc = 3600, .q = .15f, .a = .003f, .d = 1, .s = .8f, .r = .06f, .gain = .06738f },
    [MGS_WARM] = { SAW, 3, .det = 9, .wide = .6f, .fc = 620, .env = .5f, .fd = 2, .fs = .5f, .a = .5f, .d = 2, .s = .9f, .r = 1.3f, .lfo = .3f, .lfohz = .13f, .gain = .1014f },
    [MGS_GLASSPAD] = { SIN, 2, .det = 7, .wide = .6f, .fc = 4000, .a = .45f, .d = 3, .s = .8f, .r = 1.3f, .fmr = 2, .fmi = .8f, .fmd = 6, .gain = .09089f },
    [MGS_STRINGS] = { SAW, 3, .det = 11, .wide = .7f, .fc = 1700, .a = .22f, .d = 2, .s = .9f, .r = .5f, .gain = .09463f },
    [MGS_WHISTLE] = { SIN, 1, .fc = 3000, .a = .07f, .d = 1, .s = .9f, .r = .2f, .gain = .1767f },
    [MGS_FLUTE] = { TRI, 1, .fc = 1900, .a = .05f, .d = 1, .s = .85f, .r = .15f, .gain = .2289f },
    [MGS_SAX] = { SAW, 1, .fc = 1700, .env = .9f, .fd = .3f, .fs = .4f, .q = .12f, .a = .03f, .d = 1, .s = .8f, .r = .1f, .gain = .2017f },
    [MGS_TRUMPET] = { SAW, 1, .fc = 2000, .env = 1.1f, .fd = .15f, .fs = .5f, .q = .2f, .a = .03f, .d = 1, .s = .8f, .r = .1f, .gain = .1736f },
    [MGS_JGUITAR] = { SAW, 1, .fc = 600, .env = 1.3f, .fd = .25f, .a = .002f, .d = 1.6f, .r = .15f, .gain = .3484f },
    [MGS_NYLON] = { TRI, 2, .det = 3, .fc = 2300, .env = 1.6f, .fd = .12f, .a = .002f, .d = 1.3f, .r = .2f, .gain = .1668f },
    [MGS_UPRIGHT] = { TRI, 1, .sub = .1f, .fc = 700, .env = 1.4f, .fd = .12f, .a = .004f, .d = 1.6f, .r = .1f, .gain = .2467f },
};

/* pitch, how far it falls in and how fast; ring and level; a second partial;
 * noise: level, length, and the band it is kept in */
typedef struct {
    uint8_t key;
    float   f, sw, st, t, l, r2, l2, nl, nt, lp, hp;
} drum;

static const drum k_skins[] = {
    { 36, 62, .5f, .05f, .8f, 1, 1.59f, .5f, .25f, .06f, 1800, 100 }, { 41, 84, .35f, .05f, .62f, 1, 1.59f, .5f, .25f, .06f, 2000, 120 },
    { 43, 104, .3f, .05f, .52f, 1, 1.59f, .5f, .25f, .06f, 2200, 140 }, { 45, 131, .25f, .05f, .44f, 1, 1.59f, .5f, .25f, .05f, 2400, 160 },
    { 47, 158, .2f, .05f, .38f, 1, 1.59f, .5f, .25f, .05f, 2500, 180 }, { 64, 196, .12f, .04f, .32f, 1, 2.14f, .4f, .35f, .04f, 2600, 200 },
    { 63, 262, .1f, .04f, .24f, 1, 2.14f, .4f, .4f, .04f, 2600, 220 }, { 62, 300, .05f, .03f, .1f, 1, 2.14f, .4f, .8f, .03f, 2600, 250 },
    { 75, 1180, 0, .01f, .06f, 1, 1.89f, .6f, .1f, .01f, 5000, 400 }, { 70, 0, 0, .01f, 0, 0, 0, 0, 1, .07f, 7500, 2600 },
    { 69, 0, 0, .01f, 0, 0, 0, 0, 1, .13f, 6000, 1800 }, { 56, 540, 0, .01f, .17f, .6f, 1.565f, .8f, .05f, .01f, 5000, 300 }, { 0 } };
static const drum k_gm[] = {
    { 36, 50, 1.6f, .035f, .45f, 1, 0, 0, .2f, .012f, 3000, 60 }, { 35, 46, 1.3f, .04f, .45f, 1, 0, 0, .15f, .012f, 2500, 60 },
    { 38, 185, .3f, .02f, .16f, .55f, 1.78f, .5f, .8f, .22f, 8000, 700 }, { 40, 210, .3f, .02f, .16f, .55f, 1.7f, .5f, .9f, .24f, 9000, 800 },
    { 37, 820, 0, .01f, .05f, .7f, 2.1f, .7f, .3f, .02f, 7000, 600 }, { 39, 0, 0, .01f, 0, 0, 0, 0, 1, .2f, 3500, 900 },
    { 42, 0, 0, .01f, 0, 0, 0, 0, 1, .07f, 11000, 6500 }, { 44, 0, 0, .01f, 0, 0, 0, 0, 1, .09f, 10000, 5500 }, { 46, 0, 0, .01f, 0, 0, 0, 0, 1, .45f, 11000, 6000 },
    { 49, 3150, 0, .01f, 1, .08f, 1.41f, .8f, 1, 1.7f, 10500, 3500 }, { 51, 3400, 0, .01f, 1, .25f, 1.52f, .8f, .5f, .7f, 10500, 5000 },
    { 41, 88, .4f, .06f, .5f, 1, 1.5f, .3f, .2f, .05f, 3000, 80 }, { 45, 118, .4f, .06f, .45f, 1, 1.5f, .3f, .2f, .05f, 3500, 90 },
    { 48, 160, .4f, .05f, .4f, 1, 1.5f, .3f, .2f, .05f, 4000, 100 }, { 50, 195, .4f, .05f, .36f, 1, 1.5f, .3f, .2f, .05f, 4500, 120 },
    { 62, 310, .1f, .02f, .09f, 1, 1.6f, .4f, .4f, .02f, 5000, 250 }, { 63, 330, .1f, .02f, .22f, 1, 1.6f, .4f, .3f, .02f, 5000, 250 },
    { 70, 0, 0, .01f, 0, 0, 0, 0, 1, .05f, 9000, 4500 }, { 0 } };
/* 41-57 not listed fall to the nearest entry above.  Per kit: level, ring,
 * noise length, pitch, brightness */
static const struct { float g, t, nt, f, lp; } k_kit[5] = {
    { .5f, 1.5f, .9f, 1, 1 }, { .55f, .9f, 1, 1, 1 }, { .6f, .7f, .8f, 1.15f, .7f }, { .5f, .8f, 1.3f, 1.2f, .55f }, { .55f, .5f, .7f, 1.3f, 1 } };
/* what each drum lacks against the one it stands in for, dB (host/notes.mjs) */
static const struct { uint8_t syn, key; float db; } k_trim[] = {
    { MGS_KIT808, 36, -2.9f }, { MGS_KIT808, 38, -2.9f }, { MGS_KIT808, 39, 4.4f }, { MGS_KIT808, 40, 2.1f }, { MGS_KIT808, 42, 24.4f },
    { MGS_KIT808, 46, 22.3f }, { MGS_KIT808, 49, 4.4f }, { MGS_KIT808, 51, -7.2f }, { MGS_KIT808, 62, 1.7f }, { MGS_KIT808, 70, 17.6f },
    { MGS_KITEL, 36, -2.0f }, { MGS_KITEL, 39, 3.1f }, { MGS_KITEL, 40, 9.2f }, { MGS_KITEL, 41, -1.3f }, { MGS_KITEL, 42, 21.5f },
    { MGS_KITEL, 45, 0.8f }, { MGS_KITEL, 46, 21.5f }, { MGS_KITEL, 48, 0.2f }, { MGS_KITEL, 49, 11.1f }, { MGS_KITEL, 50, -0.9f },
    { MGS_KITSTD, 36, 0.1f }, { MGS_KITSTD, 37, -4.0f }, { MGS_KITSTD, 38, 4.0f }, { MGS_KITSTD, 41, -1.6f }, { MGS_KITSTD, 42, 22.9f },
    { MGS_KITSTD, 45, -0.8f }, { MGS_KITSTD, 46, 22.9f }, { MGS_KITSTD, 49, 12.4f }, { MGS_KITBRUSH, 36, 0.6f }, { MGS_KITBRUSH, 38, -13.5f },
    { MGS_KITBRUSH, 41, -0.6f }, { MGS_KITBRUSH, 44, 13.8f }, { MGS_KITBRUSH, 45, 0.2f }, { MGS_KITBRUSH, 49, 13.1f }, { MGS_KITBRUSH, 51, -4.5f },
    { MGS_SKINS, 36, -0.7f }, { MGS_SKINS, 41, -1.3f }, { MGS_SKINS, 43, 1.1f }, { MGS_SKINS, 45, 2.0f }, { MGS_SKINS, 47, 3.0f },
    { MGS_SKINS, 64, 3.0f }, { MGS_SKINS, 63, 5.3f }, { MGS_SKINS, 62, 2.9f }, { MGS_SKINS, 75, 1.7f }, { MGS_SKINS, 70, 18.4f },
    { MGS_SKINS, 69, 15.9f }, { MGS_SKINS, 56, 7.0f },
};
static const drum k_log[1] = { { 0, 220, 0, .01f, .5f, 1, 2.76f, .35f, .2f, .02f, 2500, 300 } };

/* ---- setting up ---------------------------------------------------------- */

static const int16_t k_len[8] = { 389, 456, 533, 609, 692, 777, 866, 977 }; /* at 11025 Hz, size 1 */

/* what each level has: voices, unison, longest echo in frames, room size */
static const struct { uint8_t v, uni; int16_t echo; float size; uint16_t q; } k_level[] = {
#ifdef MG_SMALL
    { MAXV, 1, 2700, .7f, 128 } };
#else
    { 10, 1, 4400, .8f, 512 }, { MAXV < 32 ? MAXV : 32, 2, 16600, 1.9f, 1024 }, { MAXV, 3, 16600, 1.9f, 1024 } };
#endif

size_t mg_synth_size(int level, size_t *lines)
{
    size_t n = (size_t)k_level[level].echo * SIDES + 512;
    for (int i = 0; i < 8; i++) n += (size_t)(k_len[i] * k_level[level].size) + 8;
    if (lines) *lines = n * 2 + k_level[level].q * sizeof(mg_sev);
    return sizeof(mg_synth);
}

void mg_synth_init(mg_synth *s, int level, void *lines)
{
    uint8_t *b = (uint8_t *)s;
    size_t   n;
    for (size_t i = 0; i < sizeof *s; i++) b[i] = 0;
    (void)mg_synth_size(level, &n);
    b = lines;
    for (size_t i = 0; i < n; i++) b[i] = 0;
    s->q = lines; s->qmask = k_level[level].q - 1u;
    int16_t *p = (int16_t *)(b + k_level[level].q * sizeof(mg_sev));
    s->dcap = k_level[level].echo;
    s->dl = s->dr = p; p += s->dcap;
    if (SIDES > 1) { s->dr = p; p += s->dcap; }
    s->pre = p; s->precap = 512; p += 512;
    for (int i = 0; i < 8; i++) { s->rcap[i] = (int)(k_len[i] * k_level[level].size) + 8; s->rb[i] = p; p += s->rcap[i]; }
    s->level = level; s->wide = level > 0; s->uni = k_level[level].uni;
    s->nv = s->maxv = k_level[level].v;
    for (int i = 0; i < SN; i++) s->sn[i] = mgf_sn((i + .5f) / SN);
    s->rnd = 12345; s->tone = s->master = s->duck = s->gain = 1;
    s->dlen = s->dto = 64; s->prel = 1; s->eg = 1; s->rx = 1;
    for (int i = 0; i < 8; i++) s->rlen[i] = 200;
}

#ifdef MG_SMALL /* the table is among the code, in flash: whole words only, so a voice has a copy of its own */
static mg_va s_va[MAXV];
__attribute__((noinline)) static float va_word(int syn, unsigned at) { union { uint32_t u; float f; } x = { ((const volatile uint32_t *)&k_va[syn - MGV_FIRST])[at / 4] }; return x.f; }
#define VA_NOTE(syn) (int8_t)far_byte(syn, offsetof(mg_va, note))
static int far_byte(int syn, unsigned at) { return (int)(((const volatile uint32_t *)&k_va[syn - MGV_FIRST])[at / 4] >> at % 4 * 8 & 255); }
#define VA(syn, field) va_word(syn, offsetof(mg_va, field))
static const mg_va *va_of(int syn, int voice)
{
    const volatile uint32_t *p = (const volatile uint32_t *)&k_va[syn - MGV_FIRST];
    union { uint32_t u; float f; } x;
    float *o = (float *)&s_va[voice];
    for (unsigned i = 0; i < sizeof(mg_va) / 4; i++) { x.u = p[i]; ((volatile uint32_t *)o)[i] = x.u; }
    return &s_va[voice];
}
#else
#define VA_NOTE(syn) k_va[(syn) - MGV_FIRST].note
#define VA(syn, field) k_va[(syn) - MGV_FIRST].field
#define va_of(syn, voice) (&k_va[(syn) - MGV_FIRST])
#endif
int   mg_va_note(int syn) { return syn >= MGV_FIRST && syn < MGV_END ? VA_NOTE(syn) : 0; }
float mg_va_rev(int syn) { return syn >= MGV_FIRST && syn < MGV_END ? VA(syn, rev) : 0; }
float mg_va_dly(int syn) { return syn >= MGV_FIRST && syn < MGV_END ? VA(syn, dly) : 0; }

/* ---- the writer's side --------------------------------------------------- */


int mg_synth_space(const mg_synth *s) { return (int)(s->qmask + 1u - (s->wr - s->rd)); }
int mg_synth_push(mg_synth *s, const mg_sev *e)
{
    if (mg_synth_space(s) <= 0) return 0;
    s->q[s->wr & s->qmask] = *e;
    FENCE();
    s->wr = s->wr + 1u;
    return 1;
}
void mg_synth_join(mg_synth *s, int deck, const mg_chan *ch, int n, const mg_room *r)
{
    for (int i = 0; i < n && i < MG_DECK; i++) s->nch[i] = ch[i];
    s->nn = n; s->nroom = *r; s->ndeck = deck;
    FENCE();
    s->req = s->req + 1u;
}
void mg_synth_piece(mg_synth *s, const mg_chan *ch, int n, const mg_room *r) { mg_synth_join(s, -1, ch, n, r); }
void mg_synth_bank(mg_synth *s, const mg_inst *t, mg_live *l) { s->bank = t; s->live = l; }
void mg_synth_sung(mg_synth *s, const mg_sung *t) { s->sung = t; }
int mg_synth_songs(const mg_synth *s, int *missed) { *missed = s->unsung; return s->songs; }
const float *mg_synth_sine(const mg_synth *s) { return s->sn; }
int      mg_synth_taken(const mg_synth *s) { return s->req == s->ack; }
void     mg_synth_mute(mg_synth *s, int ch, int on) { s->ch[ch].c.mute = (uint8_t)on; }
void     mg_synth_vol(mg_synth *s, int ch, float db) { s->ch[ch].gt = mgf_db(db); }
void     mg_synth_fade(mg_synth *s, float to, float sec) { s->fdk = DT / (sec < .01f ? .01f : sec); s->fdto = to; if (sec <= 0) s->fd = to; }
float    mg_synth_faded(const mg_synth *s) { return s->fd; }
void     mg_synth_treble(mg_synth *s, float db) { s->tone = mgf_db(db); }
void     mg_synth_master(mg_synth *s, float db) { s->master = mgf_db(db); }
void     mg_synth_limit(mg_synth *s, int v) { s->maxv = v < 4 ? 4 : v > s->nv ? s->nv : v; }
uint32_t mg_synth_frame(const mg_synth *s) { return s->frame; }
int      mg_synth_active(const mg_synth *s) { return s->active; }
void     mg_synth_pair(mg_synth *s) { s->pair = 1; }
uint32_t mg_synth_cut(const mg_synth *s) { return s->cut; }
float    mg_synth_peak(mg_synth *s, int ch) { const float p = s->ch[ch].pk; s->ch[ch].pk = 0; return p; }

/* ---- pieces and notes --------------------------------------------------- */

/* what follows from the room's numbers; the lines' lengths are left alone */
static void room_set(mg_synth *s)
{
    for (int i = 0; i < 8; i++) s->rg[i] = mgf_exp2(-9.965784f * s->rlen[i] / (MG_RATE / 2) / s->room.decay);
    s->damp = 1.0f - mgf_pow(s->room.damp, 4);
    s->dk = 1.0f - mgf_exp(-PI2 * s->room.dlp / (MG_RATE / 2));
    s->mk = s->room.lp > 9500 ? 1.0f : 1.0f - mgf_exp(-PI2 * s->room.lp / MG_RATE);
}
static int echo_len(const mg_synth *s, const mg_room *r)
{
    int n = (int)(r->dtime * (MG_RATE / 2));
    while (n > s->dcap - 1) n /= 2;
    return n < 32 ? 32 : n;
}
static int line_len(const mg_synth *s, const mg_room *r, int i)
{
    const int l = (int)(k_len[i] * r->size);
    return l > s->rcap[i] - 8 ? s->rcap[i] - 8 : l;
}
/* Every eighth block while the room of one piece turns into that of another.
 * The walls move a sample at a time: a bend of a few cents in the tail. */
void mgi_room_move(mg_synth *s)
{
    const float *a = &s->r0.size, *b = &s->r1.size;
    float       *o = &s->room.size;
    int          still = 0;
    s->rx = minf(1, s->rx + s->rk);
    for (unsigned i = 0; i < sizeof(mg_room) / sizeof(float); i++) o[i] = a[i] + (b[i] - a[i]) * s->rx;
    /* a master filter is heard in octaves; one that is out of the way at 18 kHz may as well be at 9.5 */
    s->room.lp = minf(9500, s->r0.lp) * mgf_exp2(mgf_log2(minf(9500, s->r1.lp) / minf(9500, s->r0.lp)) * s->rx);
    if (s->rx >= 1) s->room.lp = s->r1.lp;
    for (int i = 0; i < 8; i++) { const int l = line_len(s, &s->r1, i); if (s->rlen[i] != l) { s->rlen[i] += s->rlen[i] < l ? 1 : -1; still = 1; } }
    if (s->rx > .5f) s->dto = echo_len(s, &s->r1);
    s->rt = still || s->rx < 1;
    room_set(s);
}
static void chan_set(mg_synth *s, chan *c, const mg_chan *n)
{
    (void)s;
    c->c = *n;
    c->g = c->gt = mgf_db(c->c.vol); c->pan = c->c.pan;
    c->exps = c->expt = 1; c->mod = c->bend = 0; c->cc74 = c->cc74s = c->cc71 = 64; c->w = n->mute ? 0 : 1; c->pk = 0; c->last = 0;
    c->layk = 0;
}
/* a voice that ends, however it ends, gives its readers back */
void mgi_hush(mg_synth *s, voice *v)
{
    if (v->kind == 3) { mg_live_close(s->live, v->q.r); mg_live_close(s->live, v->q.old); v->q.r = v->q.old = -1; }
    v->on = 0;
}
void mgi_take_piece(mg_synth *s)
{
    int i;
    size_t n;
    if (s->ndeck >= 0) { /* beside the one that plays */
        const int d = s->ndeck * MG_DECK;
        for (i = 0; i < MAXV; i++) if (s->v[i].on && s->v[i].tr / MG_DECK == s->ndeck) mgi_hush(s, &s->v[i]);
        for (i = 0; i < s->nn; i++) { chan *c = &s->ch[d + i]; chan_set(s, c, &s->nch[i]); c->lay = c->layt = c->lays = 0; }
        if (s->n < d + s->nn) s->n = d + s->nn;
        s->r1 = s->nroom;
        FENCE();
        s->ack = s->req;
        return;
    }
    s->n = s->nn; s->room = s->r1 = s->nroom; s->rx = 1; s->rt = 0;
    for (i = 0; i < s->n; i++) { chan *c = &s->ch[i]; chan_set(s, c, &s->nch[i]); c->lay = c->layt = c->lays = 1; }
    for (i = 0; i < MAXV; i++) s->v[i].on = 0;
    if (s->live) mg_live_reset(s->live);
    /* both lines, the pre-delay and the room lie one after another */
    n = (size_t)s->dcap * SIDES + (size_t)s->precap;
    for (i = 0; i < 8; i++) n += (size_t)s->rcap[i];
    for (size_t k = 0; k < n; k++) s->dl[k] = 0;
    for (i = 0; i < 6; i++) { for (int k = 0; k < 106; k++) s->ap[i][k] = 0; s->app[i] = 0; }
    for (i = 0; i < 1024; i++) s->cb[i] = 0;
    for (i = 0; i < 8; i++) { s->rlen[i] = line_len(s, &s->room, i); s->rp[i] = 0; s->rlp[i] = 0; }
    room_set(s);
    s->prel = (int)(s->room.pre * (MG_RATE / 2)) + 1;
    if (s->prel > s->precap - 1) s->prel = s->precap - 1;
    s->dlen = s->dto = echo_len(s, &s->room); s->eg = 1;
    s->la = s->lb = s->ha = s->hb = s->hpl = s->hpr = s->ola = s->ora = 0;
    s->env = 0; s->duck = 1; s->duckhit = 0; s->gain = 1; s->lpl = s->lpr = s->tnl = s->tnr = 0;
    s->rd = s->wr; s->frame = 0;
    FENCE();
    s->ack = s->req;
}

static voice *alloc(mg_synth *s)
{
    voice *best = &s->v[0];
    float  bs = 1e9f;
    int    on = 0;
    voice *idle = 0;
    for (int i = 0; i < s->nv; i++) {
        voice *v = &s->v[i];
        if (!v->on) { if (!idle) idle = v; continue; }
        on++;
        const float k = (v->rel ? 0 : v->kind == 2 ? 2 + v->l1 * 6 + v->nl * 4 : 10.0f) + (v->kind == 2 ? 0 : v->lvl * s->ch[v->tr].lays * 4) + v->age * .0001f;
        if (k < bs) { bs = k; best = v; }
    }
    return idle && on < s->maxv ? idle : best;
}

static float ktrack(const float *t, float n)
{
    const float x = maxf(0, minf(17.99f, (n - 24) * .25f));
    const int   i = (int)x;
    return mgf_db(t[i] + (t[i + 1] - t[i]) * (x - (float)i));
}

static void drum_on(mg_synth *s, voice *v, int syn, const mg_sev *e, float vel)
{
    const drum *d;
    float g = 1, tk = 1, nk = 1, fk = 1, lk = 1;
    if (syn == MGS_LOG) { d = k_log; fk = mgf_exp2(((float)e->p - 57) / 12); g = .32f; }
    else {
        const int skins = syn == MGS_SKINS;
        d = skins ? k_skins : k_gm;
        while (d[1].key && d->key != e->p) d++;
        if (d->key != e->p) { /* not in the kit: its nearest relative */
            const drum *b = d = skins ? k_skins : k_gm;
            for (; b->key; b++) { const int x = b->key - e->p, y = d->key - e->p; if ((x < 0 ? -x : x) < (y < 0 ? -y : y)) d = b; }
        }
        if (skins) g = .48f;
        else { const int k = syn - MGS_KIT808; g = k_kit[k].g; tk = k_kit[k].t; nk = k_kit[k].nt; fk = k_kit[k].f; lk = k_kit[k].lp; }
        for (unsigned i = 0; i < sizeof k_trim / sizeof k_trim[0]; i++) if (k_trim[i].syn == syn && k_trim[i].key == e->p) { g *= mgf_db(k_trim[i].db); break; }
        /* a closed hat stops an open one */
        if (e->p == 42 || e->p == 44) for (int i = 0; i < s->nv; i++) if (s->v[i].on && s->v[i].kind == 2 && s->v[i].tr == e->tr && s->v[i].two == 46) { s->v[i].rel = 1; s->v[i].rk = .87f; }
        if ((e->p == 36 || e->p == 35) && s->room.duck > 0) s->duckhit = 1;
    }
    v->kind = 2; v->two = e->p; v->amp = g * mgf_pow(vel, 1.7f);
    v->f = d->f * fk / MG_RATE; v->r2 = d->r2; v->l1 = d->l; v->l2 = d->l2 * d->l;
    v->d1 = d->t > 0 ? mgf_exp(-6.9f * DT / (d->t * tk)) : 0; v->d2 = d->t > 0 ? mgf_exp(-6.9f * DT / (d->t * tk * .6f)) : 0;
    v->nl = d->nl; v->nd = mgf_exp(-6.9f * DT / (d->nt * nk));
    v->nlp = 1.0f - mgf_exp(-PI2 * d->lp * lk * (.45f + .55f * vel) / MG_RATE);
    v->nhp = 1.0f - mgf_exp(-PI2 * d->hp / MG_RATE);
    v->sw = d->sw; v->sk = mgf_exp(-DT / d->st);
    v->p1[0] = v->p1[1] = 0; v->z1 = v->z2 = v->z3 = v->z4 = 0;
    v->lvl = 1;
}

static voice *fresh(mg_synth *s, const mg_sev *e, uint32_t end, float vel)
{
    voice   *v = alloc(s);
    if (v->on) mgi_hush(s, v);
    uint8_t *b = (uint8_t *)v;
    for (size_t k = 0; k < sizeof *v; k++) b[k] = 0;
    v->on = 1; v->tr = e->tr; v->k = v->kto = e->p; v->end = end; v->vel = vel; v->fl = e->fl; v->fe = 1; v->am = -1;
    return v;
}
/* of two strokes on one key every other one is heard */
static int idle_turn(const mg_synth *s, const mg_region *r, const mg_sev *e) { return r->turn && (s->ch[e->tr].turn >> (e->p & 15) & 1) != (r->turn == 1); }
static const mg_region *region(const mg_synth *s, int syn, const mg_sev *e)
{
    const mg_inst *in = &s->bank[syn - MGB_FIRST];
    for (int i = 0; i < in->n; i++) {
        const mg_region *r = &in->r[i];
        if (in->va ? i == e->va % in->n : e->p >= r->kl && e->p <= r->kh && !idle_turn(s, r, e)) return r->z ? r : 0;
    }
    return 0;
}
/* a round of a held sound, or the whole of one that is not */
#define EDGE0 1500 /* a background is taken without its own beginning and end */
#define EDGE1 4400
int mgi_round_of(mg_synth *s, const mg_region *g, int first, float rate, float weight)
{
    const int n = (g->z[0] | g->z[1] << 8) * 16, lap = lap_of(g), room = n - (g->loop == 2 ? EDGE0 + EDGE1 : 0) - 2 * lap;
    if (!g->loop) return mg_live_open(s->live, g->z, g->nz, 0, n, 0, rate, weight); /* a low bell also rings longer */
    /* a held note begins anywhere, so that two of them do not sway together */
    int at = (first || g->loop == 2) && room > 0 ? (int)(rnd01(s) * .8f * (float)room) : 0;
    if (g->loop == 2) at += EDGE0;
    return mg_live_open(s->live, g->z, g->nz, at, n - (g->loop == 2 ? EDGE1 : 0), first ? 0 : lap, rate, weight);
}
static void measured(mg_synth *s, voice *v, const mg_region *r, int tune)
{
    v->kind = 3; v->tune = (float)tune;
    v->q.g = *r; v->q.g.a = maxf(r->a, s->ch[v->tr].c.atk); v->q.dr = rnd01(s); v->q.fc = s->ch[v->tr].c.drum ? 20000 : 2500 + 17000 * v->vel * v->vel;
    if (!s->wide) v->q.g.wide = 0;
    v->q.tl = 0; v->q.lead = MGL_AHEAD / B;
    if (r->ready) { /* u32 samples, the top bit set when both sides are one */
        const int mono = r->z[3] >> 7;

        v->kind = 4; v->hold = MGL_AHEAD / B; v->q.at = 0; v->q.x = 1; v->q.n = (int)((uint32_t)r->z[0] | (uint32_t)r->z[1] << 8 | (uint32_t)r->z[2] << 16);
        for (int i = 0; i < 2; i++) { const uint8_t *d = r->z + 4 + (mono ? 0 : i) * (4 + v->q.n / 2); v->q.p[i] = (int16_t)(d[0] | d[1] << 8); v->q.ix[i] = d[2]; v->q.d[i] = d + 4; for (int k = 0; k < 4; k++) v->q.h[i][k] = v->q.w[i][k] = 0; }
    } else {
        v->q.old = -1;
        v->q.r = (int16_t)mgi_round_of(s, r, 1, ratio(v->k + v->tune - r->root), mgf_pow(v->vel, 1.7f) * r->gain * s->ch[v->tr].g);
    }
    v->end += MGL_AHEAD;
    if (r->full) v->end = s->frame + MG_RATE * 14;
    float ring = r->r; /* a grace note must not ring over the note it leads to */
    if (s->ch[v->tr].c.atk > 0 && !s->ch[v->tr].c.drum) ring *= minf(1, maxf(.25f, (float)(int32_t)(v->end - MGL_AHEAD - s->frame) * (1 / (.3f * MG_RATE))));
    v->rk = mgf_exp(-DT * 7 / ring);
    v->amp = mgf_pow(v->vel, 1.7f);
    s->ch[v->tr].last = v;
}
void mgi_note_on(mg_synth *s, const mg_sev *e)
{
    chan       *c = &s->ch[e->tr];
    int         syn = c->c.syn;
    const float vel = e->v * (1.0f / 127);
    const uint32_t end = s->frame + (uint32_t)maxf(B, e->d);
    int         i;
    const mg_region *reg = 0;
    if (c->c.mute && c->w < .01f) return;
    if (syn >= MGB_FIRST) { c->turn ^= (uint16_t)(1u << (e->p & 15)); reg = s->live ? region(s, syn, e) : 0; if (!reg) syn = c->c.alt; }
    const mg_sung *song = 0;
    if (syn == MGS_SING) { const int i = (int)e->gl; if (!s->sung || i < 0 || i >= MG_SUNG || !s->sung[i].n) { s->unsung++; return; } s->songs++; song = &s->sung[i]; }
    voice *l = c->last;
    if (l && !(l->on && l->tr == e->tr)) l = 0;
    if ((e->fl & SLIDE) && l && !l->rel) { /* the same voice travels to the new pitch */
        l->kto = e->p; l->glide = mgf_exp(-DT / (e->gl > 0 ? e->gl : .025f)); l->end = end;
        if (e->fl & ACC) { l->fe = 1; l->fl |= ACC; }
        return;
    }
    if (c->c.mono && l) { l->rel = 1; l->rk = mgf_exp(-DT / .012f); }
    if (syn >= MGV_FIRST && !reg) { /* no more than four tails to a part */
        int n = 0; voice *old = 0;
        for (i = 0; i < s->nv; i++) { voice *o = &s->v[i]; if (o->on && o->tr == e->tr && o->rel) { n++; if (!old || o->age > old->age) old = o; } }
        if (n > 3) old->rk = minf(old->rk, mgf_exp(-DT / .12f));
    }
    voice *v = fresh(s, e, end, vel);
    if (!reg && s->live) /* no earlier than the measured sounds of the same piece */
        for (i = e->tr / MG_DECK * MG_DECK; i < s->n && i < (e->tr / MG_DECK + 1) * MG_DECK; i++)
            if (s->ch[i].c.syn >= MGB_FIRST) { v->hold = MGL_AHEAD / B; v->end += MGL_AHEAD; break; }
    if (song) {
        v->kind = 5; v->q.song = song->d; v->q.n = song->n; v->q.g.gain = song->gain; v->q.g.a = c->c.atk;
        v->end = s->frame + MG_RATE * 14; v->rk = mgf_exp(-DT * 7 / .25f); v->amp = mgf_pow(vel, 1.7f);
        c->last = v;
        return;
    }
    if (syn >= MGS_NPATCH && syn < MGV_FIRST) {
        drum_on(s, v, c->c.syn, e, vel);
        return;
    }
    if (reg) {
        const mg_inst *in = &s->bank[syn - MGB_FIRST];
        if (in->drum) {
            if (e->p == 42 || e->p == 44) for (i = 0; i < s->nv; i++) { voice *o = &s->v[i]; if (o->on && o->kind == 4 && o->tr == e->tr && o->two == 46) { o->rel = 1; o->rk = .87f; } }
            if ((e->p == 36 || e->p == 35) && s->room.duck > 0) s->duckhit = 1;
            v->two = e->p;
        }
        measured(s, v, reg, c->c.tune);
        if (in->drum) while (++reg < in->r + in->n) if (reg->z && e->p >= reg->kl && e->p <= reg->kh && (!reg->hard || e->v >= 96) && !idle_turn(s, reg, e)) measured(s, fresh(s, e, end, vel), reg, c->c.tune);
        return;
    }
    float am = 1;
    v->tune = c->c.tune;
    if (syn != c->c.syn) { am = mgf_db(c->c.altvol); v->tune = c->c.alttune; }
    if (syn == MGS_WHALE) { /* one long slide, four shapes of it */
        static const int8_t g0[4] = { -5, 3, 7, -2 }, g1[4] = { 1, -6, -4, 3 };
        v->k = (float)(e->p + g0[e->va & 3]); v->kto = (float)(e->p + g1[e->va & 3]); v->glide = mgf_exp(-DT / 1.7f);
    }
    float wide = 0;
    if (syn >= MGV_FIRST) {
        const mg_va *p = va_of(syn, (int)(v - s->v));
        v->kind = 1; v->va = p; v->npar = p->md > .004f ? p->npar : 0;
        v->rk = mgf_exp(-DT * 3 / p->r);
        v->amp = .34f * p->gain * mgf_pow(vel, 1.3f) * ktrack(p->kt, (float)e->p + v->tune) * am;
        for (i = 0; i < 3; i++) { v->p1[i] = rnd01(s); v->p2[i] = rnd01(s); v->p3[i] = rnd01(s); v->pm[i] = rnd01(s); }
        for (i = 0; i < 6; i++) v->sl[i] = rnd01(s);
        for (i = 0; i < v->npar; i++) {
            const float *M = p->par[i];
            v->mc[i] = rnd01(s) * .999f;
            v->ml[i] = M[1] * mgf_sqrt(p->md) * (p->mdb != 0 ? mgf_pow(M[0], p->mdb) : 1);
            v->mk[i] = mgf_exp(-DT * 6.9f / (M[2] * p->mdd));
        }
        v->fe = 0; v->oe = 1; wide = p->wide * .6f;
#ifdef MG_WIDE
        if (s->level > 1) wide = 0; /* it is wide by itself */
#endif
    } else {
        const patch *p = &k_patch[syn];
        v->p = p;
        v->rk = mgf_exp(-DT * 3 / p->r);
        v->amp = p->gain * mgf_pow(vel, 1.3f) * am;
        for (i = 0; i < 5; i++) v->p1[i] = rnd01(s);
        v->ps = rnd01(s); v->lp = rnd01(s); wide = p->wide * .7f;
        if (p->fmi > 0) v->p1[0] = v->pm[0] = 0;
    }
    if (wide > 0) { const float x = (float)((s->rnd >> 9) & 255) * (1.0f / 255); s->dc = -s->dc; if (s->dc == 0) s->dc = 1; v->pan = wide * s->dc * (.4f + .6f * x); }
    c->last = v;
}
