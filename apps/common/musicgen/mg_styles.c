/*
 * MUSICGEN - the five styles: what each one chooses once for a piece, and how
 * it writes a bar.
 *
 * Draws from a generator are never left to the order in which a compiler
 * evaluates arguments: each goes into a variable of its own first.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "mg.h"
#include "mg_synth.h"

#define N_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define PICK(R, a) ((a)[mg_idx((R), N_OF(a))])
static const mg_track k_tr0 = { .hi = 108, .lo = 12, .human = -1 };

static mg_track *track(mg_comp *c, const char *id, const char *ru, const char *en, int syn,
                       double vol, double pan, double rev)
{
    mg_track *t = &c->tr[c->ntr++];
    *t = k_tr0;
    t->id = id; t->ru = ru; t->en = en; t->syn = (int16_t)syn;
    t->vol = (float)vol; t->pan = (float)pan; t->rev = (float)rev;
    return t;
}
static double cosfade(double x) { return .5 - .5 * mg_sin(x * MG_PI + MG_PI / 2); }
static double quarter(double x) { return mg_sin(x * MG_PI / 2); }
static double arch(double x) { return mg_sin(x * MG_PI); }
static int low_of(int r) { return r > 6 ? r - 12 : r; }

static const mg_mood k_moods[6] = {
    { -.7, MG_PHRYGIAN, MG_LOCRIAN, MGPL_DARK }, { -.3, MG_AEOLIAN, MG_PHRYGIAN, MGPL_DARK },
    { .02, MG_AEOLIAN, MG_HARMONIC, MGPL_MINOR }, { .35, MG_DORIAN, MG_DORIAN, MGPL_MID },
    { .7, MG_MIXOLYDIAN, MG_MIXOLYDIAN, MGPL_LIGHT }, { 9, MG_IONIAN, MG_LYDIAN, MGPL_LIGHT },
};

/* ==== Wasteland: long sound objects, each returning on a period of its own ==== */

enum { WA, WB, WLOW, WBREATH, WWHALE, WVOICE, WSTR, WFIG, WOST, WMETAL, WBOWL, WREV, WKIT, WAIR };
enum { S_DESERT, S_TRIBE, S_FACTORY, S_TOWN, S_CULT, S_RUINS, S_VAULT };
enum { BED_CLOUD, BED_LOW, BED_MASS, BED_MONKS };
enum { FIG_NEY, FIG_BOWL, FIG_DUST, FIG_GLASS };
enum { OST_NONE, OST_LOG, OST_PULSE, OST_TWANG };
enum { KIT_NONE, KIT_ARROYO, KIT_HEART, KIT_LOOSE };
enum { TB, TBREATH, TWHALE, TVOICE, TFIG, TMETAL, TBOOM, TDRUM, TTICK, TGRIT, TRADIO, TSTR, TBOWL, TOST, TN };

static const struct wsub {
    float  lo, hi;
    int8_t a, bmass, low, fig, ost, kit;
    float  rev;
    double th[TN];
    /* sounds: beds a and b, breath, voice, figure, bowl, metal, air */
    int8_t sa, sb, sbreath, svoice, sfig, sbowl, smetal, sair;
} k_w[7] = {
    { 58, 64, BED_CLOUD, 0, -24, FIG_NEY, OST_NONE, KIT_NONE, 5,
      { .12, 0, .3, .36, .42, .5, .6, .62, .7, 2, .22, .74, .5, 9 },
      MGV_DESERT, MGV_VOICE, MGV_GUST, MGV_VOICE, MGV_FLUTE, MGV_BELL, MGV_CLANK, MGV_WAVES },
    { 76, 84, BED_CLOUD, 1, -8, FIG_NEY, OST_LOG, KIT_ARROYO, 3.4f,
      { .3, .1, .62, .4, .1, .66, .5, .04, .14, 2, 2, .85, .7, .26 },
      MGV_NECRO, MGV_MODOC, MGV_GUST, MGV_VOICE, MGV_FLUTE, MGV_BELL, MGV_CLANK, MGV_WAVES },
    { 64, 70, BED_LOW, 0, -5, FIG_BOWL, OST_PULSE, KIT_HEART, 5.5f,
      { .06, .24, .5, .66, 2, .04, .1, .56, .62, .08, .4, .2, .3, .42 },
      MGV_VATS, MGV_LAB, MGV_STEAM, MGV_VOICE, MGV_BELL, MGV_BELL, MGV_PIPE, MGV_MOTOR },
    { 60, 68, BED_MASS, 0, -21, FIG_DUST, OST_TWANG, KIT_LOOSE, 3.4f,
      { .2, .3, .5, .08, .26, .42, .56, .5, .6, 2, .34, .3, .6, .34 },
      MGV_MODOC, MGV_JUNK, MGV_GUST, MGV_VOICE, MGV_CITY, MGV_RING, MGV_CLANG, MGV_SEA },
    { 54, 60, BED_MONKS, 0, -8, FIG_BOWL, OST_NONE, KIT_HEART, 7,
      { .1, .3, .55, .03, 2, .4, .5, .6, .78, 2, 2, .66, 0, 9 },
      MGV_JUNK, MGV_GLASS, MGV_WHOOSH, MGV_VOICE, MGV_BELL, MGV_BELL, MGV_PIPE, MGV_JUPITER },
    { 58, 64, BED_CLOUD, 1, -20, FIG_DUST, OST_NONE, KIT_LOOSE, 4.6f,
      { .08, 0, .2, .12, .16, .3, .5, .64, .74, 2, .28, .7, .45, 9 },
      MGV_NECRO, MGV_DESERT, MGV_WHISTLE, MGV_VOICE, MGV_CITY, MGV_BELL, MGV_CLANG, MGV_ELECTRIC },
    { 58, 66, BED_LOW, 1, -7, FIG_GLASS, OST_PULSE, KIT_HEART, 5,
      { .05, .34, .02, .5, .38, .16, .46, .66, .58, .3, .2, .6, .24, .3 },
      MGV_CAVERN, MGV_LAB, MGV_STEAM, MGV_VOICE, MGV_PING, MGV_RING, MGV_CLANG, MGV_JUPITER },
};
static const int8_t k_voices[5][3] = { { 0, 1, 0 }, { 4, 3, 1 }, { 2, 1, 0 }, { 0, -1, 0 }, { 4, 5, 4 } };
static const int8_t k_figs[7][6] = { /* length first */
    { 3, 4, 3, 0 }, { 4, 0, 2, 1, 0 }, { 4, 7, 6, 4, 4 }, { 4, 4, 5, 4, 2 }, { 4, 0, 4, 3, 1 }, { 5, 7, 4, 5, 4, 1 }, { 4, 2, 1, 0, -1 } };
static const double k_rh[4][5] = { { .25, .25, 1.5, 2, 1 }, { .5, .25, .75, 2, 1 }, { .75, .25, 1, 1.5, 1 }, { .25, .5, .25, 2.5, 1 } };
static const int8_t k_wost[4][6] = { { 0, 0, 7, 0, 3, 0 }, { 0, 7, 0, 10, 7, 0 }, { 0, 0, 0, 7, 0, 8 }, { 0, 12, 7, 0, 3, 7 } };
static const double k_wostr[4][5] = { { 0, 1.5, 2, 3.5 }, { 0, .75, 1.5, 3 }, { 0, 1, 1.75, 2.5, 3.5 }, { 0, .5, 2, 2.5 } };

static mg_loop per(mg_rng *R, const int *n, int nn, double lo, double hi)
{
    mg_loop l;
    l.n = n[mg_idx(R, nn)];
    l.o = mg_i(R, 0, 3);
    l.t = mg_r(R, lo, hi);
    l.v = mg_i(R, 0, 5);
    return l;
}
static int make_fig(mg_fig *f, const int8_t *g, const double *rh, double q)
{
    const int n = g[0];
    for (int i = 0; i < n; i++) { f[i].t = q; f[i].d = i == n - 1 ? 2.4 : rh[i]; f[i].g = g[i + 1]; q += rh[i]; }
    return n;
}
static void w_make(mg_comp *c, mg_rng *R)
{
    const int          sub = c->isub;
    const struct wsub *S = &k_w[sub];
    c->bpm = mg_r(R, S->lo, S->hi);
    c->push = .08; c->human = .012; c->free = c->opt_free;
    c->key = mg_i(R, -5, 3);
    (void)mg_i(R, 0, 2); /* which rendering of a bed; here there is one */
    const float fv = S->fig == FIG_NEY ? 0 : S->fig == FIG_BOWL ? -2 : S->fig == FIG_DUST ? 0 : -6;
    mg_track *t;
    track(c, "a", "Гул", "Bed", S->sa, -2, 0, 0);
    track(c, "b", "Второй слой", "Second bed", S->sb, sub == S_CULT ? -8 : -4, 0, 0);
    track(c, "low", "Низ", "Low", MGV_VATS, S->low, 0, 0);
    track(c, "breath", "Вздохи", "Breaths", S->sbreath, -5.5, 0, 0);
    t = track(c, "whale", "Стоны", "Moans", MGS_WHALE, -2, 0, .9f); t->dly = .15f;
    track(c, "voice", "Голоса", "Voices", S->svoice, 4, 0, 0);
    track(c, "str", "Наплывы", "Swells", MGV_SWELL, -9, 0, 0);
    track(c, "fig", "Фигура", "Figure", S->sfig, fv - 4 + (S->sfig == MGV_FLUTE ? 3 : 0), -.2, 0);
    t = track(c, "ost", "Петля", "Loop", S->ost >= OST_PULSE ? MGV_RENO : MGS_LOG, S->ost >= OST_PULSE ? (S->ost == OST_TWANG ? -7 : -7) : -5, .22, .55); t->dly = .35f;
    track(c, "metal", "Лязг", "Metal", S->smetal, -2, 0, 0);
    track(c, "bowl", "Чаша", "Bowl", S->sbowl, -4, .3, 0);
    track(c, "rev", "Обратный металл", "Reversed", MGS_REVMETAL, -12, 0, .5);
    t = track(c, "kit", "Шкуры", "Skins", MGS_SKINS, 4, 0, .35); t->drum = 1; t->dly = .06f;
    track(c, "air", S->th[TGRIT] < 1 ? "Рокот" : "Эфир", S->th[TGRIT] < 1 ? "Rumble" : "Air", S->sair, S->th[TGRIT] < 1 ? -9 : -6, 0, 0);
    for (int i = 0; i < c->ntr; i++) {
        t = &c->tr[i];
        t->lo = 12; t->hi = 100;
        if (t->syn >= MGV_FIRST) {
            /* effects stay near the pitch they were taken at; tunes play where written */
            const int from = i == WBREATH ? 59 : i == WMETAL ? 57 : i == WAIR ? 60 : 54 + c->key;
            const int note = mg_va_note(t->syn);
            t->tune = note ? (int16_t)((int)mg_round((note - from) / 12.0) * 12) : t->syn == MGV_PING ? 12 : 0;
            t->rev = mg_va_rev(t->syn) * .8f; t->dly = mg_va_dly(t->syn);
        }
    }
    c->fx = (mg_fx){ 1.8, S->rev, .4, .04, .75, .5, 1700, 2600, 1.15, 0, 3 };

    static const int p34[2] = { 3, 4 }, p456[3] = { 4, 5, 6 }, p23[2] = { 2, 3 }, p35[2] = { 3, 5 }, p46[2] = { 4, 6 }, p57[2] = { 5, 7 }, p443[3] = { 4, 4, 3 };
    c->u.w.breath = per(R, p34, 2, 0, 1.5);
    c->u.w.whale = per(R, p456, 3, 0, 2);
    c->u.w.metal = per(R, p23, 2, .5, 3);
    c->u.w.metal2 = per(R, p35, 2, 1, 3.5);
    c->u.w.bowl = per(R, p46, 2, 0, 0);
    c->u.w.radio = per(R, p57, 2, 0, 2);
    c->u.w.str = per(R, p443, 3, 0, 0);
    if (sub == S_RUINS || mg_ch(R, .4)) { /* a breath turns into a moan */
        c->u.w.whale.n = c->u.w.breath.n; c->u.w.whale.o = c->u.w.breath.o; c->u.w.whale.t = c->u.w.breath.t + 2.2;
    }
#define K(k, s_, v_, t_) do { c->u.w.kit[c->u.w.nkit].key = (k); c->u.w.kit[c->u.w.nkit].s = (int8_t)(s_); c->u.w.kit[c->u.w.nkit].v = (v_); c->u.w.kit[c->u.w.nkit++].th = (t_); } while (0)
    int x, y, z;
    switch (S->kit) {
    case KIT_ARROYO:
        x = mg_idx(R, 2) ? 7 : 6; y = mg_idx(R, 2) ? 11 : 10; z = mg_idx(R, 2) ? 9 : 7;
        K(36, 0, 1, 0); K(36, x, .7, .15); K(41, y, .6, .3); K(43, 14, .5, .45); K(64, 4, .6, .35); K(63, z, .5, .5);
        K(62, 12, .55, .4); K(47, 13, .5, .6); K(45, 3, .45, .7); K(36, 8, .75, .55); K(64, 2, .4, .8); K(63, 5, .4, .85);
        break;
    case KIT_HEART:
        x = mg_idx(R, 2) ? 6 : 5; y = mg_idx(R, 2) ? 13 : 11; z = mg_idx(R, 2) ? 12 : 4;
        K(36, 0, 1, 0); K(41, x, .65, .2); K(36, 8, .8, .35); K(43, y, .55, .5); K(56, z, .4, .3); K(56, 7, .3, .6);
        K(45, 14, .5, .7); K(47, 10, .4, .8);
        break;
    case KIT_LOOSE:
        x = mg_idx(R, 2) ? 6 : 3;
        K(41, 0, .8, 0); K(64, x, .5, .25); K(43, 8, .6, .3); K(63, 11, .45, .5); K(36, 0, .8, .45); K(62, 14, .45, .6); K(45, 5, .45, .75);
        break;
    default:
        x = mg_idx(R, 2) ? 10 : 3;
        K(36, 0, .9, 0); K(36, x, .6, .3); K(41, 8, .6, .5); K(43, 13, .5, .7);
    }
    static const char *const ticks[3] = { "x..xx..x..x.x..x", "x.xx.x.xx.xx.x.x", "..x.x..x..x.x.xx" };
    static const int8_t tk[3] = { 70, 69, 75 }, cols[4][2] = { { 1, 0 }, { 2, 1 }, { 4, 5 }, { 6, 4 } };
    c->u.w.tick = PICK(R, ticks); c->u.w.tickkey = PICK(R, tk);
    c->u.w.voice = PICK(R, k_voices);
    int8_t o[4] = { 0, 1, 2, 3 };
    mg_shuf(R, o, 4);
    c->u.w.col[0] = cols[o[0]][0]; c->u.w.col[1] = cols[o[0]][1];
    static const double q1[3] = { .5, 1, 1.5 }, q2[3] = { 0, .5, 1 };
    const int     g = mg_idx(R, 7);
    const double *rh = PICK(R, k_rh);
    double        q = PICK(R, q1);
    c->u.w.nfig[0] = make_fig(c->u.w.fig[0], k_figs[g], rh, q);
    c->u.w.ost = PICK(R, k_wost);
    x = mg_idx(R, 4);
    c->u.w.ostr = k_wostr[x]; c->u.w.nostr = x == 2 ? 5 : 4;
    int g2 = mg_idx(R, 6);
    if (g2 >= g) g2++;
    rh = PICK(R, k_rh); q = PICK(R, q2);
    c->u.w.nfig[1] = make_fig(c->u.w.fig[1], k_figs[g2], rh, q);
    c->u.w.nfig[2] = c->u.w.nfig[0];
    for (int i = 0; i < c->u.w.nfig[0]; i++) {
        c->u.w.fig[2][i] = c->u.w.fig[0][i];
        c->u.w.fig[2][i].g += c->u.w.fig[0][0].g > 4 ? -2 : 2;
    }
}

/* A motif is recognisable but does not come back word for word for a few
 * phrases.  Returns the number of notes, 0 for a rest. */
static int develop(mg_rng *R, const mg_fig *base, int n, double rest, mg_fig *m)
{
    enum { SAME, TAIL, SEQ, FRAG, ANSWER, RHYTHM, ORN, LONG, REST };
    const double w[9] = { 2.2, 3, 2.2, 1.8, 1.8, 2, 1.6, 1.2, rest };
    static const int8_t tail[5] = { -2, -1, 1, 2, 3 }, seq[4] = { -2, -1, 1, 2 };
    const int z = n - 1, op = mg_w(R, w, 9);
    int i;
    for (i = 0; i < n; i++) m[i] = base[i];
    if (op == REST) return 0;
    if (op == TAIL) m[z].g += PICK(R, tail);
    if (op == SEQ) { const int k = PICK(R, seq); for (i = 0; i < n; i++) m[i].g += k; }
    if (op == FRAG) {
        static const double gap[3] = { .5, .75, 1 };
        if (!mg_ch(R, .5)) { m[0] = m[n - 2]; m[1] = m[n - 1]; }
        m[1].d = 2.2; m[0].t = mg_max(m[0].t, .5); m[1].t = m[0].t + PICK(R, gap);
        return 2;
    }
    if (op == ANSWER) {
        /* the first note changes under the others' feet, as in the original */
        const int p = m[z].g;
        for (i = 0; i < n; i++) {
            const int d = m[i].g - m[0].g;
            m[i].g = p + (m[0].g > p ? -1 : 1) * (int)mg_round((d < 0 ? -d : d) * .7);
        }
        for (i = 0; i < n; i++) m[i].t += .5;
    }
    if (op == RHYTHM) {
        static const double st[4] = { 0, .5, 1, 1.5 };
        const double *r = PICK(R, k_rh);
        double t = PICK(R, st);
        for (i = 0; i < n; i++) { m[i].t = t; if (i < z) m[i].d = r[i]; t += r[i]; }
    }
    if (op == ORN && z > 0) {
        m[n] = m[z];
        m[z].d = .25; m[z].g = m[n].g + 1 + mg_idx(R, 2);
        m[n].t += .25;
        n++;
    }
    if (op == LONG) {
        static const double st[3] = { 0, .5, 1 };
        const int k = mg_i(R, 0, 1);
        m[0] = m[k < z ? k : z];
        m[0].d = 3; m[0].t = PICK(R, st);
        if (mg_ch(R, .5)) return 1;
        m[1].t = m[0].t + 2; m[1].d = 1.8; m[1].g = m[0].g - 1;
        return 2;
    }
    if (op != RHYTHM && mg_ch(R, .35)) { const double k = mg_idx(R, 2) ? .5 : -.5; for (i = 0; i < n; i++) m[i].t += k; }
    for (i = 0; i < n; i++) m[i].t = mg_max(0, m[i].t);
    return n;
}
static int fresh_seen(const uint32_t *h, int n, uint32_t k)
{
    for (int i = 0; i < n; i++) if (h[i] == k) return 1;
    return 0;
}
static void fresh_put(uint32_t *h, int8_t *n, int keep, uint32_t k)
{
    if (*n == keep) { for (int i = 1; i < keep; i++) h[i - 1] = h[i]; (*n)--; }
    h[(*n)++] = k;
}
static uint32_t mix(uint32_t h, int v) { return (h ^ (uint32_t)(v + 4096)) * 16777619u; }

static void w_metal(mg_comp *c, const mg_loop *l, double vel, mg_rng *Q)
{
    static const int8_t p1[6] = { 0, -5, -9, 4, -12, 2 }, p2[6] = { 0, -5, 2, 4, -7, 2 };
    mg_cc(c, WMETAL, mg_max(0, l->t - .05), 10, 64 + (l->v % 2 ? 1 : -1) * 34);
    mg_n(c, WMETAL, l->t, 5, 60 + (c->opt_real ? 0 : p1[l->v]) + (c->ten > .7 ? -2 : 0), vel)->va = (uint8_t)l->v;
    if (c->e > .55 || k_w[c->isub].kit == KIT_HEART) {
        static const double gap[4] = { .5, .75, 1, 1.25 };
        double g = .75;
        if (c->free) { if (!mg_ch(Q, .6)) return; g = PICK(Q, gap); }
        mg_n(c, WMETAL, l->t + g, 4, c->opt_real ? 60 : 55 + p2[l->v], vel * .5)->va = (uint8_t)(l->v + 1);
    }
}

static void w_bar(mg_comp *c)
{
    const struct wsub *S = &k_w[c->isub];
    const double e = c->e, ten = c->ten, val = c->val;
    const int    sb = c->sb, T = c->key + 60, abs = c->bar, free = c->free, left = c->csec->bars - sb;
    const int    br = c->csec->k == MGK_BREATH || c->csec->k == MGK_INTRO, intro = c->csec->k == MGK_INTRO;
    const int    real = c->opt_real; /* rendered effects have a pitch of their own */
    const int    monks = S->a == BED_MONKS, cloud = S->a == BED_CLOUD;
    mg_rng       R = mg_R(c, "w");
    int8_t       pcs[6];
    const int    np = mg_pcs(c, pcs);
    int          i;
#define NEAR_(p) mg_nearest((p), pcs, np, 0)
#define LV(k) mg_lv(c, S->th[k], .2)
#define HIT(l) (mg_mod(abs - (l).o, (l).n) == 0)

    /* two beds breathe against each other and overlap */
    if (sb % 4 == 0) {
        const double w = (left < 4 ? left : 4) * 4;
        const int    up = (abs >> 2) % 2 == 0, base = cloud ? T : T - 12, low = T - 24;
        mg_n(c, WA, 0, w + 3.5, base, .82);
        mg_n(c, WA, .1, w + 3.5, cloud ? NEAR_(base + 7) : base + (monks ? 7 : 12), .55 + .1 * e);
        if (e > .5) mg_n(c, WA, .2, w + 3, base + 12, .4);
        mg_ramp(c, WA, 11, 0, w, up ? 60 : 118, up ? 118 : 60, 10, cosfade);
        mg_cc(c, WA, 0, 74, (c->isub == S_DESERT ? 46 : 56) + e * 14 + val * 6);
        const double lb = LV(TB);
        if (lb != 0) {
            const int d = c->u.w.col[(abs >> 2) % 2], p = T + mg_deg(c, d);
            mg_n(c, WB, .4, w + 3, S->bmass ? p - 12 : p, .72 * lb);
            if (e > .35) mg_n(c, WB, .8, w + 2, NEAR_(p + 5), .5 * lb);
            if (ten > .55) { const int q = mg_ch(&R, .5) ? 1 : 6; mg_n(c, WB, w * .35, w * .6, T + q, mg_lerp(.25, .7, (ten - .55) * 2.2)); }
            mg_ramp(c, WB, 11, 0, w, up ? 120 : 42, up ? 42 : 120, 8, cosfade);
        }
        mg_n(c, WLOW, 0, w + 2, low + low_of(c->chord->bass), .6 + .35 * e);
        if (ten > .7) mg_n(c, WLOW, w / 2, w / 2, low + 1, .4);
        mg_ramp(c, WLOW, 11, 0, w, 74, 112, 8, cosfade);
        const double g = S->th[TGRIT] < 1 ? LV(TGRIT) : 0;
        if (g != 0) mg_n(c, WAIR, 0, w + 1, real ? 60 : 57 + (e > .6 ? 3 : 0), .7 * g);
    }
    /* objects on long returns */
    if (LV(TBREATH) != 0 && HIT(c->u.w.breath)) {
        mg_rng Q = mg_R(c, "br");
        if (!(free && mg_ch(&Q, .22))) {
            const double t = free ? mg_clamp(c->u.w.breath.t + mg_r(&R, -.8, .8), 0, 3.5) : c->u.w.breath.t;
            mg_n(c, WBREATH, t, 6, 60 + (abs % 2 || real ? 0 : -3), (.55 + .3 * ten) * LV(TBREATH))->va = (uint8_t)c->u.w.breath.v;
        }
    }
    if (LV(TWHALE) != 0 && HIT(c->u.w.whale)) {
        mg_rng Q = mg_R(c, "wh");
        if (!(free && mg_ch(&Q, .22))) {
            const double t = free ? mg_clamp(c->u.w.whale.t + mg_r(&R, -.8, .8), 0, 3.9) : c->u.w.whale.t;
            mg_n(c, WWHALE, t, 7, real ? 60 : T - (ten > .6 ? 12 : 0) + 3 * (abs % 3 == 0 ? 1 : 0), .7 * LV(TWHALE))->va = (uint8_t)(c->u.w.whale.v + (ten > .5 ? abs % 3 : 0));
        }
    }
    if (S->th[TRADIO] < 1 && S->th[TGRIT] > 1 && LV(TRADIO) != 0 && HIT(c->u.w.radio)) {
        static const int8_t p[3] = { 57, 60, 63 };
        mg_cc(c, WAIR, 0, 10, c->u.w.radio.v % 2 ? 40 : 92);
        const int q = real ? 60 : PICK(&R, p);
        mg_n(c, WAIR, c->u.w.radio.t, 5.5, q, .7);
    }
    const double lm = LV(TMETAL);
    if (lm != 0 && !(br && e < .1)) {
        const mg_loop *m1 = &c->u.w.metal, *m2 = &c->u.w.metal2;
        if (free) {
            static const double off[7] = { 0, 0, -.75, -.5, .5, .75, 1.25 };
            mg_rng Q = mg_R(c, "metal");
            if (HIT(*m1) ? !mg_ch(&Q, .25) : mg_ch(&Q, .06)) {
                mg_loop l = *m1;
                l.t = mg_clamp(l.t + PICK(&Q, off), 0, 3.5);
                if (mg_ch(&Q, .35)) l.v = mg_i(&Q, 0, 5);
                w_metal(c, &l, .72 * lm * mg_r(&Q, .75, 1), &R);
            }
            if (e > S->th[TMETAL] + .22 && HIT(*m2) && !mg_ch(&Q, .25)) {
                mg_loop l = *m2;
                l.t = mg_clamp(l.t + PICK(&Q, off), 0, 3.5);
                if (mg_ch(&Q, .35)) l.v = mg_i(&Q, 0, 5);
                w_metal(c, &l, .55, &R);
            }
        } else {
            if (HIT(*m1)) w_metal(c, m1, .72 * lm, &R);
            if (e > S->th[TMETAL] + .22 && HIT(*m2)) w_metal(c, m2, .55, &R);
        }
    }
    if (LV(TBOWL) != 0 && HIT(c->u.w.bowl)) {
        mg_n(c, WBOWL, 0, 10, T - (abs % 2 ? 12 : 0), .7 * LV(TBOWL))->va = (uint8_t)(ten < .4 ? 0 : abs % 2);
        if (ten > .65) mg_n(c, WBOWL, 2, 8, T + 1 - 12, .4);
    }

    /* voices: two or three long syllables with a breath between */
    const double vo = LV(TVOICE);
    const int    q4 = abs % 4;
    if (vo != 0 && !intro && (monks ? q4 < 3 : q4 < 2) && mg_on(c, "voice", monks ? 1 : .8)) {
        if (q4 == 0 || !c->mem.hasvp) {
            static const double kw[4] = { 3, 1, 1, .6 }, sw[3] = { 3, 1.2, .8 };
            static const int8_t kv[4] = { 0, -1, 1, 2 };
            mg_rng   V = mg_R(c, "voice");
            int8_t   v[3];
            uint32_t h = 0;
            int      s = 0;
            for (i = 0; i < 12; i++) {
                const int8_t *src = mg_ch(&V, .4) ? c->u.w.voice : PICK(&V, k_voices);
                const int     k = kv[mg_w(&V, kw, 4)];
                h = MG_HASH0;
                for (int j = 0; j < 3; j++) { v[j] = (int8_t)(src[j] + k); h = mix(h, v[j]); }
                s = mg_w(&V, sw, 3);
                h = mix(h, s);
                if (!fresh_seen(c->mem.vph, c->mem.nvph, h)) break;
            }
            fresh_put(c->mem.vph, &c->mem.nvph, 2, h);
            for (int j = 0; j < 3; j++) c->mem.vpv[j] = v[j];
            c->mem.vps = (int8_t)s; c->mem.hasvp = 1;
        }
        const int    s = c->mem.vps, dn = monks ? 12 : 0, p = T + mg_deg(c, c->mem.vpv[q4 % 3]) - dn;
        const double w = monks ? 3.5 : 3.9;
        if (s == 2 && q4 == 1) mg_n(c, WVOICE, 2, 1.9, T + mg_deg(c, c->mem.vpv[2]) - dn, .6 * vo);
        if (!(s == 1 && q4 == 1 && !monks)) mg_n(c, WVOICE, .1, s == 2 && q4 == 1 ? 2 : w, p, .8 * vo);
        mg_ramp(c, WVOICE, 11, 0, w, 38, 120, 5, quarter);
        mg_ramp(c, WVOICE, 11, w * .55, w, 120, 48, 5, 0);
        mg_ramp(c, WVOICE, 1, 1.4, w, 0, 46, 4, 0);
        mg_bend(c, WVOICE, .1, val < 0 ? -1.5 : -.8, .9);
    }
    if (LV(TSTR) != 0 && HIT(c->u.w.str)) { /* a bright swell of strings */
        const double w = (left < 2 ? left : 2) * 4;
        const int    p[3] = { T - 12, NEAR_(T - 5), T + mg_deg(c, ten > .5 ? 1 : 2) };
        for (i = 0; i < 3; i++) mg_n(c, WSTR, 0, w, p[i], .7 * LV(TSTR));
        mg_ramp(c, WSTR, 11, 0, w * .4, 20, 122, 7, 0);
        mg_ramp(c, WSTR, 11, w * .45, w, 122, 24, 7, 0);
        mg_ramp(c, WSTR, 74, 0, w * .4, 34, 74 + 20 * e, 6, 0);
        mg_ramp(c, WSTR, 74, w * .45, w, 74 + 20 * e, 36, 6, 0);
    }

    /* a short figure */
    const double fi = LV(TFIG);
    if (fi != 0 && !intro && abs % (e > .55 || S->kit == KIT_ARROYO ? 2 : 4) == (S->kit == KIT_ARROYO ? 0 : 1) && mg_on(c, "fig", .9)) {
        (void)mg_f(&R);
        mg_rng        F = mg_R(c, "fig");
        const int     firstt = c->mem.figsec != c->sec, h = c->csec->h - 'A', ney = S->fig == FIG_NEY;
        const mg_fig *base = c->u.w.fig[h];
        mg_fig        m[8];
        int           n = 0;
        uint32_t      k = 0;
        c->mem.figsec = c->sec;
        for (i = 0; i < 12; i++) {
            if (firstt && !i) { n = c->u.w.nfig[h]; for (int j = 0; j < n; j++) m[j] = base[j]; }
            else n = develop(&F, base, c->u.w.nfig[h], e > .55 ? .8 : 1.6, m);
            k = n ? MG_HASH0 : 7;
            for (int j = 0; j < n; j++) if (m[j].t <= 3.9) k = mix(mix(k, (int)mg_round(m[j].t * 4)), m[j].g);
            if (!fresh_seen(c->mem.figh, c->mem.nfigh, k)) break;
        }
        fresh_put(c->mem.figh, &c->mem.nfigh, 4, k);
        for (i = 0; i < n; i++) {
            if (m[i].t > 3.9) continue;
            mg_n(c, WFIG, m[i].t, m[i].d * (ney ? .98 : 3), T + (ney ? 12 : 0) + mg_deg(c, m[i].g), (i ? .62 : .78) * fi);
            if (!ney) continue;
            mg_bend(c, WFIG, m[i].t, i ? -.6 : -2, i ? .12 : .25);
            if (m[i].d > 1) {
                mg_ramp(c, WFIG, 1, m[i].t + .5, m[i].t + m[i].d, 0, 80, 5, 0);
                for (int j = 0; j <= 5; j++) mg_pb(c, WFIG, m[i].t + m[i].d * (.72 + .05 * j), -.32 * j);
            } else mg_cc(c, WFIG, m[i].t, 1, 0);
        }
    }
    /* ostinato: a dull string, a log or a pulse */
    const double os = S->ost ? LV(TOST) : 0;
    if (os != 0 && mg_on(c, "ost", .85) && !(br && e < .25)) {
        static const int8_t turn[7] = { 2, 3, 5, 7, 8, 10, 12 }, addd[3] = { 0, 7, 10 };
        static const double addt[3] = { 2.75, 3.25, 3.75 };
        struct { double t; int i, d; } ph[5], x[6];
        mg_rng    O = mg_R(c, "ost");
        const int full = e >= S->th[TOST] + .12, lg = S->ost == OST_LOG, no = c->u.w.nostr;
        const int base = T + (lg ? 0 : -12) + (S->ost == OST_PULSE ? -12 : 0);
        const int8_t fifth = (int8_t)mg_mod(T + 7, 12);
        int8_t    pf[7];
        int       n = 0, m = 0, np2 = np;
        uint32_t  k = 0;
        for (i = 0; i < np; i++) pf[i] = pcs[i];
        pf[np2++] = fifth;
        for (i = 0; i < no; i++) if (full || i % 2 == 0) { ph[n].t = c->u.w.ostr[i]; ph[n].i = i; ph[n++].d = c->u.w.ost[((lg ? abs : abs % 2) * no + i) % 6]; }
        for (int tr = 0; tr < 12; tr++) {
            for (i = 0; i < n; i++) { x[i].t = ph[i].t; x[i].i = ph[i].i; x[i].d = ph[i].d; }
            m = n;
            if (!(!tr && mg_ch(&O, .4))) {
                const int j = mg_i(&O, 1, n - 1), op = mg_idx(&O, 5); /* drop turn turn late add */
                if (op == 0) { for (i = j; i < m - 1; i++) x[i] = x[i + 1]; m--; }
                if (op == 1 || op == 2) x[j].d = PICK(&O, turn);
                if (op == 3) x[j].t += mg_idx(&O, 2) ? .25 : -.25;
                if (op == 4) { x[m].t = PICK(&O, addt); x[m].i = 1; x[m++].d = PICK(&O, addd); }
            }
            k = MG_HASH0;
            for (i = 0; i < m; i++) k = mix(mix(k, (int)mg_round(x[i].t * 4)), mg_nearest(base + x[i].d, pf, np2, 0));
            if (!fresh_seen(c->mem.osth, c->mem.nosth, k)) break;
        }
        fresh_put(c->mem.osth, &c->mem.nosth, 2, k);
        for (i = 0; i < m; i++) mg_n(c, WOST, x[i].t, S->ost == OST_TWANG ? 2.4 : .8, mg_nearest(base + x[i].d, pf, np2, 0), (x[i].i ? .58 : .78) * os);
    }

    /* hits */
    const double dr = LV(TDRUM) * (br && e < .5 ? .55 : 1);
    if (dr != 0) for (i = 0; i < c->u.w.nkit; i++) {
        const int    s = c->u.w.kit[i].s;
        const double v = c->u.w.kit[i].v, t = c->u.w.kit[i].th;
        if (!(e - S->th[TDRUM] >= t * (1 - S->th[TDRUM]) * 1.15)) continue;
        double o = 0;
        if (free) {
            static const double a[3] = { -.25, .25, .5 }, b[2] = { .25, .5 };
            if (mg_ch(&R, s ? .2 : .14)) continue;
            if (mg_ch(&R, .14)) o = s ? PICK(&R, a) : PICK(&R, b);
        } else if (mg_ch(&R, .08)) o = .25;
        const double vv = v * dr * mg_r(&R, .85, 1);
        mg_n(c, WKIT, s / 4.0 + o, .4, c->u.w.kit[i].key, vv);
    }
    const double ti = LV(TTICK) * (br ? .5 : 1);
    if (ti != 0) for (i = 0; i < 16; i++) if (c->u.w.tick[i] == 'x' || (e > .7 && mg_ch(&R, .4))) mg_n(c, WKIT, i / 4.0, .1, c->u.w.tickkey, (i % 4 ? .2 : .32) * ti);
    if (e > .8 && !br) {
        mg_pat(c, WKIT, 36, "X..x..X.x..x..x.", .85);
        mg_pat(c, WKIT, 43, "..x...x..x....xx", .6);
        if (!free) mg_pat(c, WKIT, 56, "....x.......x...", .5);
        else { /* a tin can that comes when it likes */
            static const double st[3] = { 1, 1.5, 2.5 }, gaps[9] = { 1.5, 2.5, 3, 3.5, 4.5, 5, 6.5, 7.5, 9 }, ec[3] = { .25, .5, .75 };
            mg_mem      *m = &c->mem;
            const double now = abs * 4;
            if (m->canat < 0 || m->canat < now - 8) m->canat = now + PICK(&R, st);
            while (m->canat < now + 3.9) {
                uint32_t h = mg_hash_i(mg_hash_s(c->h0, "can"), (int)m->canat);
                if (m->canat != (int)m->canat) h = mg_hash_s(h, ".5");
                mg_rng C = mg_rng_new(mg_hash_i(mg_hash_s(h, "@"), c->bar));
                const double t = m->canat - now;
                if (t >= 0) {
                    const double v = mg_r(&C, .22, .5);
                    mg_n(c, WKIT, t, .4, 56, v);
                    if (mg_ch(&C, .25)) { const double x = PICK(&C, ec); mg_n(c, WKIT, t + x, .4, 56, .2); }
                }
                double g[9];
                int    n = 0;
                for (i = 0; i < 9; i++) if (gaps[i] != m->cangap) g[n++] = gaps[i];
                m->cangap = g[mg_idx(&C, n)];
                m->canat += m->cangap;
            }
        }
        static const int8_t fill[6] = { 47, 45, 45, 43, 41, 36 };
        if (c->lastbar) for (i = 0; i < 6; i++) mg_n(c, WKIT, 2.5 + i / 4.0, .2, fill[i], .55 + i * .07);
    }
    /* the seam: reversed metal lands exactly on the beat */
    const double rv = 3 * c->qps;
    if (c->lastbar && e > .16 && rv < 4) mg_n(c, WREV, 4 - rv, rv, 60, .5 + .4 * e)->va = (uint8_t)c->u.w.metal.v;
}

/* ==== Acid: a 303 line is written eighty times and the best one kept ==== */

enum { A303, A303B, ASUB, AKIT, AHAT, ASTAB, APAD, ASWELL };

static double metric(int s) { return s == 0 ? 1 : s % 8 == 0 ? .85 : s % 4 == 0 ? .7 : s % 2 == 0 ? .45 : .2; }

static double acid_try(mg_acid *a, uint32_t seed, int k, double busy)
{
    static const double w[9] = { 7, 2.6, 2, 2, 1.6, 1.1, 1.3, 1.2, .8 };
    static const int8_t dv[9] = { 0, 7, 2, 6, 4, 1, -1, -7, 3 };
    mg_rng R = mg_rng_new(mg_hash_i(seed, k));
    int s, n = 0, oct = 0, sl = 0, off = 0, ac = 0, zero = 0, run = 0, mr = 0, uniq = 0, prev = 0;
    for (s = 0; s < 16; s++) {
        a[s].on = s == 0 || mg_ch(&R, busy + (s % 4 == 2 ? .12 : 0) - (s % 4 == 0 ? .08 : 0));
        a[s].s = (int8_t)s; a[s].slide = 0; a[s].acc = 0; a[s].d = 0; a[s].pr = 0;
        if (!a[s].on) continue;
        a[s].d = dv[mg_w(&R, w, 9)];
        a[s].acc = (int8_t)mg_ch(&R, s % 4 ? .3 : .16);
        a[s].pr = metric(s) * .4 + mg_f(&R) * .6;
    }
    for (s = 1; s < 16; s++) if (a[s].on && a[s - 1].on && mg_ch(&R, .34)) a[s].slide = 1;
    for (s = 0; s < 16; s++) {
        if (!a[s].on) continue;
        const int d = a[s].d;
        if (n) { const int x = d - prev; if (x >= 6 || x <= -6) oct++; run = x ? 0 : run + 1; if (run > mr) mr = run; }
        prev = d; n++;
        sl += a[s].slide; off += s % 4 != 0; ac += a[s].acc; zero += d == 0;
        uniq |= 1 << mg_mod(d, 7);
    }
    int u = 0;
    for (; uniq; uniq >>= 1) u += uniq & 1;
    return -mg_abs(oct - 3.5) - mg_abs(sl - 4) * .8 - mg_abs(u - 4) * 1.4 - mg_abs(ac - 4) * .6 + off * .15
           - mg_max(0, mr - 2) * 2 - (zero < 3 ? 3 : 0) + mg_f(&R);
}
static void acid_line(mg_acid *a, mg_rng *R, char h, int two, double busy)
{
    char     nm[3] = { h, two ? '2' : 0, 0 };
    double   bs = -1e9;
    int      best = 0;
    const uint32_t seed = mg_hash_s(mg_hash_i(mg_hash_s(MG_HASH0, nm), (int32_t)mg_floor(mg_f(R) * 1e9)), ":");
    for (int k = 0; k < 80; k++) { const double s = acid_try(a, seed, k, busy); if (s > bs) { bs = s; best = k; } }
    (void)acid_try(a, seed, best, busy);
}
static void a_make(mg_comp *c, mg_rng *R)
{
    static const double bpm[3][2] = { { 120, 126 }, { 130, 138 }, { 134, 140 } };
    static const char *const oh[2] = { "..x...x...x...x.", "..x...x...x..x.." };
    static const char *const perc[3] = { ".o4.o.4o..4.o.6.", "4..o4..o..4.o...", "..4..o4..4..o.4." };
    static const double stab[4][3] = { { 1.5, 3.5 }, { .75, 2.25, 3.75 }, { 1.5, 2.25 }, { .5, 2.75 } };
    const int sub = c->isub;
    mg_track *t;
    c->bpm = mg_r(R, bpm[sub][0], bpm[sub][1]);
    c->push = .06; c->human = 0; c->swing = sub == 0 ? .14 : .05;
    c->key = mg_i(R, -5, 3);
    for (int i = 0; i < 3; i++) {
        acid_line(c->u.a.lines[i], R, (char)('A' + i), 0, sub == 1 ? .74 : .64);
        acid_line(c->u.a.lines[i + 3], R, (char)('A' + i), 1, .42);
    }
    c->u.a.oh = PICK(R, oh); c->u.a.perc = PICK(R, perc);
    const int sx = mg_idx(R, 4);
    c->u.a.stab = stab[sx]; c->u.a.nstab = sx == 1 ? 3 : 2;
    c->u.a.fase = mg_f(R);
    const int saw = mg_ch(R, .6);
    t = track(c, "303", "303 A", "303 A", saw ? MGS_ACIDSAW : MGS_ACIDSQ, -8.2, -.08, .07);
    t->dly = .2f; t->tight = 1; t->mono = 1; t->lo = 28; t->hi = 72; t->duck = .2f;
    t->env = (float)mg_r(R, .35, .7); t->decay = (float)mg_r(R, .2, .6);
    t = track(c, "303b", "303 B", "303 B", MGS_ACIDSQ, -10.4, .3, .15);
    t->dly = .35f; t->tight = 1; t->mono = 1; t->lo = 40; t->hi = 84; t->env = .45f; t->decay = .25f; t->duck = .2f;
    t = track(c, "sub", "Саб", "Sub", MGS_SUBB, -11.6, 0, 0); t->tight = 1; t->lo = 28; t->hi = 46; t->duck = .7f;
    t = track(c, "kit", "Ударные", "Drums", MGS_KIT808, 2, 0, .05); t->drum = t->tight = 1;
    t = track(c, "hat", "Тарелки", "Hats", MGS_KIT808, 2, .12, .07); t->drum = t->tight = 1;
    t = track(c, "stab", "Стэбы", "Stabs", sub == 0 ? MGS_ORGAN : MGS_PLUCK, sub == 0 ? -5 : -9.4, -.2, .35); t->dly = .35f; t->lo = 50; t->hi = 80; t->duck = .4f;
    t = track(c, "pad", "Подклад", "Pad", MGS_SUPERSAW, -18.5, 0, .5); t->cho = .2f; t->lo = 48; t->hi = 76; t->duck = .75f;
    track(c, "swell", "Наплыв", "Swell", MGS_SWELL, -3, 0, .4);
    c->fx = (mg_fx){ 1, 1.6, .3, .02, .75, .45, 3600, 17000, 1.5, .6, 1 };
}
static void a_line(mg_comp *c, int id, const mg_acid *A, int oct, double dens, double vel, mg_rng *M, int root)
{
    static const int8_t add[3] = { 0, 7, 4 }, mut[4] = { 7, -7, 1, 2 };
    mg_acid q[17];
    int     s;
    for (s = 0; s < 16; s++) {
        q[s] = A[s];
        if (!A[s].on) {
            if (M && mg_ch(M, .18)) { q[s].on = 1; q[s].d = PICK(M, add); q[s].acc = (int8_t)mg_ch(M, .4); q[s].slide = (int8_t)mg_ch(M, .3); }
        } else if (s && A[s].pr > dens + .35) q[s].on = 0;
        else if (M && s > 7 && mg_ch(M, .25)) q[s].d = (int8_t)(q[s].d + PICK(M, mut));
    }
    q[16].on = 0;
    for (s = 0; s < 16; s++) {
        if (!q[s].on) continue;
        const int tie = q[s + 1].on && q[s + 1].slide;
        int p = root + oct + mg_deg(c, q[s].d);
        if (mg_mod(q[s].d, 7) == 4 && c->ten > .7) p--;
        mg_ev *x = mg_n(c, id, s / 4.0, tie ? .27 : q[s].acc ? .2 : .14, p, (q[s].acc ? 1 : .72) * vel);
        if (q[s].slide && s && q[s - 1].on) x->fl |= MG_SLIDE;
        if (q[s].acc) x->fl |= MG_ACC;
        x->gl = .028f;
    }
}
static void a_bar(mg_comp *c)
{
    const double e = c->e, ten = c->ten;
    const int    sb = c->sb, k = c->csec->k, brk = k == MGK_BREAK, fill = c->lastbar, bars = c->csec->bars;
    const int    root = c->key + 36 + low_of(c->chord->root), h = c->csec->h - 'A';
    int          i;
    if (!(brk && sb >= 1) && !(k == MGK_BUILD && e < .15))
        mg_pat(c, AKIT, 36, fill && e > .4 ? "X...X...X...X.6." : e > .75 && sb % 4 == 3 ? "X...X...X..xX..." : "X...X...X...X...", 1);
    if (e > .3 && !brk) { mg_pat(c, AKIT, 39, "....x.......x...", .8); if (e > .65) mg_pat(c, AKIT, 40, "....x.......x..7", .5); }
    if (e > .16) mg_pat(c, AHAT, 42, e > .5 ? "o.xoo.xoo.xoo.xo" : "..x...x...x...x.", .62);
    if (e > .4 && !(brk && sb < 4)) mg_pat(c, AHAT, 46, c->u.a.oh, .55);
    if (e > .55) mg_pat(c, AHAT, 70, "oooooooooooooooo", .5);
    if (e > .45) mg_pat(c, AKIT, 62, c->u.a.perc, .5);
    if (e > .82) mg_pat(c, AHAT, 51, "x.x.x.x.x.x.x.x.", .4);
    if (fill && e > .35) for (i = 0; i < 8; i++) mg_n(c, AKIT, 2 + i / 4.0, .2, 38, .3 + i * .075);
    if (c->first && e > .4) mg_n(c, AHAT, 0, 2, 49, .7);
    /* one line for a section; it mutates at the end of each four */
    mg_rng       mr = mg_R(c, "mut"), *M = sb % 4 == 3 ? &mr : 0;
    const double ph = (c->bar + c->u.a.fase * 16) / 16 * MG_PI * 2, prog = (double)(sb + 1) / bars;
    const int    rise = brk || k == MGK_BUILD;
    const double cut = mg_clamp(.16 + e * .5 + .16 * mg_sin(ph) + (rise ? prog * .35 : 0) + ten * .06, .05, 1);
    const double cut2 = mg_clamp(.16 + e * .5 + .16 * mg_sin(ph + MG_PI / 8) + (rise ? (prog + 1.0 / bars) * .35 : 0) + ten * .06, .05, 1);
    for (i = A303; i <= A303B; i++) { mg_ramp(c, i, 74, 0, 4, cut * 118, cut2 * 118, 8, 0); mg_cc(c, i, 0, 71, 62 + ten * 55 + e * 8); }
    if (!(k == MGK_BUILD && sb < 2 && c->sec == 0 && e < .12)) a_line(c, A303, c->u.a.lines[h], 12, .4 + e * .7, .95, M, root);
    if (e > .6 && mg_on(c, "303b", .8) && !brk) a_line(c, A303B, c->u.a.lines[h + 3], 24, .3 + e * .6, .8, M, root);
    if (e > .35 && !brk) for (i = 0; i < 4; i++) mg_n(c, ASUB, i + .5, .4, root, .85);
    int8_t    pcs[5], v[5];
    const int np = mg_pcs(c, pcs);
    if ((e > .5 && mg_on(c, "stab", .65)) || (brk && e > .2)) {
        mg_vl(c, 0, pcs, np, 55, 74, 3, v);
        for (i = 0; i < c->u.a.nstab; i++) for (int j = 0; j < 3; j++) mg_n(c, ASTAB, c->u.a.stab[i], .22, v[j], .6);
    }
    if (brk || (c->isub == 2 && e > .45)) {
        if (sb % 2 == 0) { mg_vl(c, 1, pcs, np, 52, 74, 4, v); for (i = 0; i < 4; i++) mg_n(c, APAD, 0, 8, v[i], .65); }
        mg_ramp(c, APAD, 74, 0, 4, 40 + prog * 50, 44 + prog * 55, 4, 0);
    }
    if (fill) mg_n(c, ASWELL, 4 - 2.1 * c->qps > 0 ? 4 - 2.1 * c->qps : 0, 2.1 * c->qps, 60, .7);
}

/* ==== Synthwave ==== */

enum { SKIT, SBASS, SPAD, SARP, SLEAD, SBELL, SCHOIR, SGTR, SSWELL };

static void s_make(mg_comp *c, mg_rng *R)
{
    static const double bpm[4][2] = { { 96, 112 }, { 104, 124 }, { 80, 94 }, { 126, 146 } };
    static const char *const b1[3] = { "0.0.0.0.0.0.0.0.", "0..0..0.0..0..0.", "0...0.0.0...0.7." };
    static const char *const b2[5] = { "0070007000700070", "0.7.0.7.0.7.0.7.", "0000000000000000", "0.000.000.000.70", "00.000.000.000.7" };
    static const char *const b3[4] = { "0.7.0.7.0.7.0.7.", "0.0.7.0.0.0.7.7.", "0..00.7.0..00.7.", "0.007.000.007.00" };
    static const int8_t f[4][8] = { { 0, 1, 2, 3, 4, 3, 2, 1 }, { 0, 2, 1, 3, 2, 4, 3, 5 }, { 0, 1, 2, 4, 0, 1, 2, 5 }, { 5, 3, 2, 0, 4, 3, 1, 0 } };
    static const int16_t bell[3] = { MGS_CRYSTAL, MGS_VIBES, MGS_EPIANO };
    const int sub = c->isub;
    mg_track *t;
    int       i;
    c->bpm = mg_r(R, bpm[sub][0], bpm[sub][1]);
    c->push = .06; c->human = .003;
    c->key = mg_i(R, -5, 4);
    c->u.s.bass = sub == 3 ? PICK(R, b3) : sub == 2 ? PICK(R, b1) : PICK(R, b2);
    for (i = 0; i < 16; i++) c->u.s.arp[i] = (int8_t)mg_i(R, 0, 5);
    const int8_t *q = PICK(R, f);
    for (i = 0; i < 16; i++) if (mg_ch(R, .85)) c->u.s.arp[i] = q[i % 8];
    const int loud = mg_idx(R, 2) == 0, bl = mg_idx(R, 3);
    if (sub == 3) { /* a console's four voices, and a chord is played one note at a time, fast */
        t = track(c, "kit", "Ударные", "Drums", MGS_KITCHIP, -4, 0, .02); t->drum = t->tight = 1;
        t = track(c, "bass", "Бас", "Bass", MGS_CHIPBASS, -5.5, 0, 0); t->tight = 1; t->lo = 33; t->hi = 57;
        t = track(c, "pad", "Перебор аккорда", "Fast chord", MGS_CHIPCHORD, -7, -.25, .06); t->tight = t->mono = 1; t->lo = 50; t->hi = 84;
        t = track(c, "arp", "Арпеджио", "Arpeggio", MGS_CHIPARP, -7, .3, .06); t->dly = .2f; t->tight = 1; t->lo = 60; t->hi = 96;
        t = track(c, "lead", "Соло", "Lead", MGS_CHIPLEAD, -7, 0, .1); t->dly = .22f; t->tight = t->mono = 1; t->lo = 60; t->hi = 93;
        t = track(c, "bell", "Колокольчики", "Bells", MGS_CHIPBELL, -6, -.35, .12); t->dly = .35f; t->tight = 1; t->lo = 72; t->hi = 103;
        t = track(c, "choir", "Второй голос", "Second voice", MGS_CHIPLEAD, -15, .2, .1); t->lo = 50; t->hi = 76;
        t = track(c, "gtr", "Низкий прямоугольник", "Low pulse", MGS_CHIPARP, -13, -.2, .04); t->tight = 1; t->lo = 38; t->hi = 64;
        track(c, "swell", "Наплыв", "Swell", MGS_CHIPSWELL, -6, 0, .1);
        c->fx = (mg_fx){ .6, .9, .3, .02, .75, .35, 6000, 18000, 1.1, 0, 0 };
        return;
    }
    t = track(c, "kit", "Ударные", "Drums", MGS_KITEL, -6, 0, .12); t->drum = t->tight = 1;
    t = track(c, "bass", "Бас", "Bass", MGS_ANABASS, -7.1, 0, .02); t->tight = 1; t->lo = 28; t->hi = 52; t->duck = .55f;
    t = track(c, "pad", "Подклад", "Pad", MGS_SUPERSAW, -12, 0, .4); t->cho = .25f; t->lo = 46; t->hi = 76; t->duck = .5f;
    t = track(c, "arp", "Арпеджио", "Arpeggio", MGS_PLUCK, -10.2, .25, .3); t->dly = .35f; t->tight = 1; t->lo = 55; t->hi = 91; t->duck = .25f;
    t = track(c, "lead", "Соло", "Lead", MGS_LEAD, loud ? -8.3 : -11.2, 0, .4); t->dly = .35f; t->mono = 1; t->lo = 55; t->hi = 88;
    t = track(c, "bell", "Колокольчики", "Bells", bell[bl], -5, -.3, .5); t->dly = .4f; t->lo = 60; t->hi = 96;
    t = track(c, "choir", "Хор", "Choir", MGS_CHOIR, -11, 0, .55); t->lo = 50; t->hi = 76;
    t = track(c, "gtr", "Гитара", "Guitar", MGS_DIST, -12, -.25, .2); t->cut = 3800; t->lo = 38; t->hi = 64;
    track(c, "swell", "Наплыв", "Swell", MGS_SWELL, -3, 0, .4);
    c->fx = (mg_fx){ 1.3, 2.6, .28, .03, .75, .42, 4200, 18000, 1.2, .45, 0 };
}
static void s_bar(mg_comp *c)
{
    const double e = c->e, ten = c->ten;
    const int    sb = c->sb, k = c->csec->k, brk = k == MGK_BREAK, ch = k == MGK_CH, root = c->key + 36 + low_of(c->chord->bass), T = c->key + 60;
    int8_t       pcs[5], v[5];
    const int    np = mg_pcs(c, pcs);
    int          i;
    if (e > .22 && !brk) {
        mg_pat(c, SKIT, 36, c->isub == 2 ? "X.....3.X.5....." : e > .5 ? "X...X...X...X..6" : "X.......X.3.....", 1);
        mg_pat(c, SKIT, 40, "....X.......X...", .95);
        if (e > .6) mg_pat(c, SKIT, 39, "....x.......x...", .5);
        mg_pat(c, SKIT, 42, e > .55 ? "xoooxoooxoooxooo" : "x.o.x.o.x.o.x.o.", .5);
        if (e > .6) mg_pat(c, SKIT, 46, "..x...x...x...x.", .42);
        static const int8_t d[8] = { 50, 50, 48, 48, 45, 45, 41, 41 };
        if (c->lastbar) for (i = 0; i < 8; i++) if (e > .5 || i % 2 == 0) mg_n(c, SKIT, 2 + i / 4.0, .2, d[i], .6 + i * .05);
        if (c->first) mg_n(c, SKIT, 0, 2, 49, .7);
    } else if (brk && e > .15) mg_pat(c, SKIT, 42, "x...o...x...o...", .4);
    int same = 1;
    for (i = 0; c->chord->sym[i] || c->nchord->sym[i]; i++) if (c->chord->sym[i] != c->nchord->sym[i]) { same = 0; break; }
    if (e > .12 && !(brk && sb < 4)) for (i = 0; i < 16; i++) {
        const char x = c->u.s.bass[i];
        if (x == '.' || (e < .35 && i % 2)) continue;
        int p = root + (x == '7' ? 12 : 0);
        if (i > 13 && !same && e > .4) p = root + (c->nchord->bass > c->chord->bass ? 2 : -2);
        mg_n(c, SBASS, i / 4.0, .2, p, i % 4 ? .68 : .88);
    }
    mg_cc(c, SBASS, 0, 74, 40 + e * 48);
    if (c->fresh || sb % 4 == 0) {
        const double l = c->hold * 4 - .1;
        mg_vl(c, 0, pcs, np, 50, 74, 4, v);
        if (c->isub != 3) for (i = 0; i < 4; i++) mg_n(c, SPAD, 0, l, v[i], .55 + e * .2);
        if (e > .7 || brk) for (i = 1; i < 4; i++) mg_n(c, SCHOIR, 0, l, v[i], .6);
    }
    if (c->isub == 3) {
        if (e > .2) { mg_vl(c, 0, pcs, np, 50, 74, 4, v); for (i = 0; i < 32; i++) mg_n(c, SPAD, i / 8.0, .115, v[i % 4] + 12, i % 8 ? .5 : .62); }
    } else mg_cc(c, SPAD, 0, 74, 34 + e * 50);
    if (e > .3 || brk || k == MGK_INTRO) {
        mg_vl(c, 1, pcs, np, 60, 79, 3, v);
        for (i = 0; i < 16; i++) {
            const int x = c->u.s.arp[i];
            if (e < .45 && i % 2) continue;
            if (i % 4) { mg_rng Q = mg_Ri(c, "ar", i); if (mg_ch(&Q, .08)) continue; }
            mg_n(c, SARP, i / 4.0, .2, v[x % 3] + (x > 2 ? 12 : 0), (i % 4 ? .52 : .7) * (ch ? .85 : 1));
        }
        mg_ramp(c, SARP, 74, 0, 4, 40 + e * 40 + 14 * mg_sin(c->bar / 3.0), 40 + e * 40 + 14 * mg_sin((c->bar + 1) / 3.0), 4, 0);
    }
    const int lead = ch || (c->csec->h == 'A' && k != MGK_INTRO && c->sec > 0 && e > .3);
    if (lead && e > .25) {
        mg_pnote  q[16];
        const int n = mg_play(c, T, q);
        c->inth = 1;
        for (i = 0; i < n; i++) {
            mg_ev *x = mg_n(c, SLEAD, q[i].t, q[i].d * .97, q[i].p, q[i].strong ? .85 : .72);
            if (q[i].t > 0 && q[i].d <= 1 && q[i].orn > .7) x->fl |= MG_SLIDE;
            x->gl = .03f;
            if (q[i].d >= 1.5) mg_ramp(c, SLEAD, 1, q[i].t + .4, q[i].t + q[i].d, 0, 90, 4, 0); else mg_cc(c, SLEAD, q[i].t, 1, 0);
            if (ch && e > .8) mg_n(c, SBELL, q[i].t, q[i].d, q[i].p + 12, .5);
        }
        c->inth = 0;
    } else if (e > .2 && sb % 2 == 0) {
        mg_vl(c, 2, pcs, np, 72, 88, 3, v);
        for (i = 0; i < 3; i++) mg_n(c, SBELL, i * 1.5, 1.5, v[2 - i], .55);
    }
    if ((c->isub == 1 ? e > .5 : e > .85) && !brk) {
        static const double t[8] = { 0, .5, .75, 1.5, 2, 2.5, 2.75, 3.5 };
        for (i = 0; i < 8; i++) { mg_n(c, SGTR, t[i], .24, root + 12, i % 4 ? .6 : .8); mg_n(c, SGTR, t[i], .24, root + 19 - (ten > .8 ? 1 : 0), .6); }
    }
    if (c->lastbar) mg_n(c, SSWELL, mg_max(0, 4 - 2.1 * c->qps), 2.1 * c->qps, 60, .6);
}

/* ==== Space: loops of incommensurable length, and the Berlin school ==== */

enum { PPAD, PPAD2, PLOW, PBELL, PPNO, PSEQ, PSEQ2, PLEAD, PKIT };

static void p_make(mg_comp *c, mg_rng *R)
{
    static const int8_t len[5] = { 7, 11, 13, 17, 19 }, dg[7] = { 4, 6, 7, 8, 9, 11, 2 }, sq[8] = { 0, 4, 7, 2, 6, 7, 4, 9 }, sq2[5] = { 7, 9, 11, 14, 8 };
    static const double ad[3] = { 0, .5, .25 };
    static const int16_t s1[3] = { MGS_WARM, MGS_STRINGS, MGS_CHOIR }, s2[3] = { MGS_CHOIR, MGS_FLUTE, MGS_STRINGS }, s3[3] = { MGS_CRYSTAL, MGS_EPIANO, MGS_VIBES },
        s4[3] = { MGS_EPIANO, MGS_PIANO, MGS_PIANO }, s5[3] = { MGS_FLUTE, MGS_CHOIR, MGS_STRINGS };
    mg_track *t;
    int       i;
    c->bpm = c->isub == 1 ? mg_r(R, 96, 112) : mg_r(R, 60, 72);
    c->push = .08; c->human = .012;
    c->key = mg_i(R, -6, 5);
    for (i = 0; i < 5; i++) {
        c->u.sp.loops[i].len = len[i] + PICK(R, ad);
        c->u.sp.loops[i].at = mg_r(R, 0, 6);
        c->u.sp.loops[i].deg = PICK(R, dg);
        c->u.sp.loops[i].th = i * .13;
    }
    c->u.sp.seq[0] = 0;
    for (i = 1; i < 8; i++) c->u.sp.seq[i] = PICK(R, sq);
    for (i = 0; i < 6; i++) c->u.sp.seq2[i] = PICK(R, sq2);
    i = PICK(R, s1); t = track(c, "pad", "Подклад", "Pad", i, -7, 0, .6); t->cho = .3f; t->lo = 44; t->hi = 76;
    i = PICK(R, s2); t = track(c, "pad2", "Верхний слой", "High pad", i, -8, 0, .7); t->lo = 55; t->hi = 90;
    t = track(c, "low", "Бурдон", "Drone", MGS_DRONE, -15.5, 0, .2); t->lo = 24; t->hi = 46;
    i = PICK(R, s3); t = track(c, "bell", "Капли", "Drops", i, -6, -.3, .7); t->dly = .5f; t->lo = 55; t->hi = 96;
    i = PICK(R, s4); t = track(c, "pno", "Пианино", "Piano", i, -3, .25, .6); t->dly = .4f; t->cut = 4500; t->lo = 48; t->hi = 88;
    t = track(c, "seq", "Секвенция", "Sequence", MGS_PLUCK, -14, -.2, .25); t->dly = .4f; t->tight = 1; t->lo = 36; t->hi = 76;
    t = track(c, "seq2", "Секвенция 2", "Sequence 2", MGS_PLUCK, -14.2, .4, .35); t->dly = .5f; t->tight = 1; t->lo = 55; t->hi = 90;
    i = PICK(R, s5); t = track(c, "lead", "Голос", "Voice", i, -8, 0, .7); t->dly = .4f; t->mono = 1; t->lo = 55; t->hi = 84;
    t = track(c, "kit", "Пульс", "Pulse", MGS_KIT808, -1, 0, .3); t->drum = 1;
    c->fx = (mg_fx){ 1.9, 7, .3, .05, 1.5, .55, 2800, 14000, 1, 0, 1 };
}
static void p_bar(mg_comp *c)
{
    const double e = c->e, b0 = c->bar * 4.0;
    const int    sb = c->sb, T = c->key + 60, bl = c->isub == 1;
    int8_t       pcs[8], v[5];
    const int    np = mg_pcs(c, pcs);
    int          i;
    if (c->fresh || sb % 4 == 0) {
        const double h = (c->hold < 4 ? c->hold : 4) * 4;
        mg_vl(c, 0, pcs, np, 50, 72, 4, v);
        for (i = 0; i < 4; i++) mg_n(c, PPAD, i * .15, h + .5, v[i], .6);
        mg_ramp(c, PPAD, 11, 0, h, 55, 112, 6, arch);
        mg_n(c, PLOW, 0, h, T - 24 + low_of(c->chord->bass), .55 + e * .25);
        if (e > .22) {
            mg_vl(c, 1, pcs, np, 66, 86, 2, v);
            for (i = 0; i < 2; i++) mg_n(c, PPAD2, 1, h - 1, v[i], .5);
            mg_ramp(c, PPAD2, 11, 1, h, 30, 100, 6, arch);
        }
    }
    int8_t px[8];
    int    nx = np;
    for (i = 0; i < np; i++) px[i] = pcs[i];
    if (c->val > 0) px[nx++] = (int8_t)mg_mod(T + 2, 12);
    for (i = 0; i < 5; i++) {
        const double at = c->u.sp.loops[i].at, len = c->u.sp.loops[i].len;
        if (!(e + .12 > c->u.sp.loops[i].th)) continue;
        for (int k = -(int)mg_floor(-((b0 - at) / len)); at + k * len < b0 + 4; k++) {
            const double t = at + k * len - b0;
            if (t < 0) continue;
            const int p = mg_nearest(T + mg_deg(c, c->u.sp.loops[i].deg) + (i > 2 ? 12 : 0), px, nx, 0), id = i % 2 ? PPNO : PBELL;
            mg_rng l = mg_Ri(c, "l", i), m = mg_Ri(c, "m", i);
            mg_n(c, id, t, 3.5, p, .42 + .2 * mg_f(&l));
            if (mg_ch(&m, .3)) mg_n(c, id, t + .5, 3, mg_nearest(p + 4, pcs, np, 0), .34);
        }
    }
    if (bl ? e > .12 : e > .55) {
        for (i = 0; i < 8; i++) {
            const int d = mg_deg(c, c->u.sp.seq[i]);
            for (int k = 0; k < np; k++) px[k] = pcs[k];
            nx = np;
            if (i % 2) px[nx++] = (int8_t)mg_mod(T + d, 12);
            const int p = mg_nearest(T - 24 + d + (bl ? 0 : 12), px, nx, 0);
            mg_n(c, PSEQ, i / 4.0, .18, p, i ? .6 : .85);
            mg_n(c, PSEQ, 2 + i / 4.0, .18, p, i ? .6 : .85);
        }
        mg_cc(c, PSEQ, 0, 74, 38 + e * 45 + 18 * mg_sin(c->bar / 5.0));
    }
    if (bl ? e > .4 : e > .72) for (int s = 0; s < 16; s++) {
        const int d = c->u.sp.seq2[(c->bar * 16 + s) % 6];
        if (s % 2 == 0 || e > .7) mg_n(c, PSEQ2, s / 4.0, .16, mg_nearest(T + mg_deg(c, d), pcs, np, 0), s % 3 ? .45 : .62);
    }
    if (e > .3 && mg_on(c, "ld", .7) && sb % 8 < 5) {
        mg_pnote  q[16];
        const int n = mg_play(c, T, q);
        c->inth = 1;
        for (i = 0; i < n; i++) {
            mg_n(c, PLEAD, q[i].t, q[i].d, q[i].p, .62);
            if (q[i].d > 1.5) mg_ramp(c, PLEAD, 1, q[i].t + .5, q[i].t + q[i].d, 0, 60, 4, 0); else mg_cc(c, PLEAD, q[i].t, 1, 0);
        }
        c->inth = 0;
    }
    if (e > .6) {
        mg_pat(c, PKIT, 36, e > .8 ? "x...x...x...x..." : "x.......x.......", .7);
        if (e > .7) { mg_pat(c, PKIT, 42, "..o...o...o...o.", .6); mg_pat(c, PKIT, 39, "....o.......o...", .6); }
    }
}

/* ==== Lo-fi ==== */

enum { LKEYS, LBASS, LMEL, LANS, LPAD, LKIT, LNOISE };

static void l_make(mg_comp *c, mg_rng *R)
{
    static const char *const kk[4] = { "X..x..x...x.....", "X.....x..xx.....", "X..o..x.x..x....", "X......x.xx...5." };
    static const double c0[2][2] = { { 0, 1.4 }, { 1.75, 1.5 } }, c1[1][2] = { { 0, 3.6 } }, c2[2][2] = { { 0, .9 }, { 1.5, 2 } }, c3[2][2] = { { .02, 1.5 }, { 2.5, 1 } };
    static const int16_t kj[2] = { MGS_PIANO, MGS_EPIANO }, ks[4] = { MGS_EPIANO, MGS_PIANO, MGS_EPIANO, MGS_PIANO };
    static const int16_t mj[3] = { MGS_SAX, MGS_TRUMPET, MGS_JGUITAR }, ms[5] = { MGS_VIBES, MGS_NYLON, MGS_TRUMPET, MGS_FLUTE, MGS_JGUITAR };
    static const int16_t an[3] = { MGS_NYLON, MGS_JGUITAR, MGS_VIBES };
    const int sub = c->isub, jazz = sub == 1, rain = sub == 2;
    mg_track *t;
    int       i;
    c->bpm = jazz ? mg_r(R, 84, 104) : mg_r(R, 70, 84);
    c->push = .08;
    c->key = mg_i(R, -5, 6);
    c->human = .013;
    c->swing = jazz ? .55 : mg_r(R, .3, .5);
    c->swinggrid = jazz ? .5 : .25;
    c->u.l.k = PICK(R, kk);
    i = mg_idx(R, 4);
    c->u.l.comp = i == 0 ? c0 : i == 1 ? c1 : i == 2 ? c2 : c3; c->u.l.ncomp = i == 1 ? 1 : 2;
    i = jazz ? PICK(R, kj) : PICK(R, ks);
    t = track(c, "keys", "Клавиши", "Keys", i, -4, -.12, .33); t->cho = .25f; t->cut = 3000; t->atk = .035f; t->lo = 45; t->hi = 80;
    (void)mg_idx(R, 2);
    t = track(c, "bass", "Бас", "Bass", MGS_UPRIGHT, -1, 0, .06); t->cut = 1600; t->atk = .018f; t->lo = 28; t->hi = 52;
    i = jazz ? PICK(R, mj) : PICK(R, ms);
    t = track(c, "mel", "Мелодия", "Melody", i, -4, .18, .43); t->dly = .25f; t->cut = 4200; t->atk = .04f; t->lo = 55; t->hi = 86;
    i = PICK(R, an);
    t = track(c, "ans", "Подголосок", "Answer", i, -5, -.35, .48); t->dly = .3f; t->cut = 3800; t->atk = .04f; t->lo = 55; t->hi = 84;
    t = track(c, "pad", "Струнные", "Strings", MGS_STRINGS, -9, 0, .45); t->cut = 2400; t->lo = 50; t->hi = 74;
    if (!jazz) (void)mg_idx(R, 3);
    t = track(c, "kit", "Ударные", "Drums", jazz ? MGS_KITBRUSH : MGS_KITSTD, jazz ? 4 : -2, 0, .14); t->atk = .008f; t->drum = 1; t->human = .009f;
    t = track(c, "noise", rain ? "Дождь" : "Пыль", rain ? "Rain" : "Dust", rain ? MGS_WIND : MGS_CRACKLE, rain ? -18 : -10, 0, .1); t->lo = 60; t->hi = 96;
    c->fx = (mg_fx){ .9, 1.5, .5, .02, .75, .3, 2200, jazz ? 12000 : 7000, 1.4, .2, 3 };
}
static void l_bar(mg_comp *c)
{
    const double e = c->e, ten = c->ten;
    const int    sb = c->sb, k = c->csec->k, T = c->key + 60, jazz = c->isub == 1;
    const int    root = T - 24 + low_of(c->chord->bass), nroot = T - 24 + low_of(c->nchord->bass), brk = k == MGK_BREAK || k == MGK_INTRO;
    int8_t       pcs[5], v[5];
    const int    np = mg_pcs(c, pcs), left = c->csec->bars - sb;
    mg_rng       R = mg_R(c, "j");
    int          i;
    if (sb % 4 == 0) mg_n(c, LNOISE, 0, (left < 4 ? left : 4) * 4 + .3, c->isub == 2 ? 94 : 72, .75);
    /* the keys leave the root out: third, seventh, extensions */
    const int o = np > 3, vp = np - o, nv = vp > 4 ? 4 : vp < 3 ? 3 : vp;
    mg_vl(c, 0, pcs + o, vp, 50, 72, nv, v);
    static const double whole[1][2] = { { 0, 3.8 } };
    const double (*comp)[2] = brk ? whole : c->u.l.comp;
    for (int j = 0; j < (brk ? 1 : c->u.l.ncomp); j++) {
        const double t = comp[j][0];
        if (t > 0 && mg_ch(&R, .2)) continue;
        for (i = 0; i < nv; i++) mg_n(c, LKEYS, t + i * .02, comp[j][1], v[i], (t != 0 ? .5 : .62) * mg_lerp(.85, 1.1, e));
    }
    if (e > .5 && mg_ch(&R, .4)) for (i = nv - 2; i < nv; i++) mg_n(c, LKEYS, 3.5, .3, v[i], .42);
    if (!(k == MGK_INTRO && e < .25)) {
        if (jazz && e > .35 && !brk) { /* walking: into the next chord by a semitone */
            const int a = mg_nearest(root + 4, pcs, np, 1), b = mg_nearest(root + 7, pcs, np, 1), ap = nroot + (mg_ch(&R, .6) ? -1 : 1);
            const int w[4] = { root, a, b, ap };
            for (i = 0; i < 4; i++) mg_n(c, LBASS, i, .92, w[i], i % 2 ? .7 : .8);
            if (mg_ch(&R, .25)) mg_n(c, LBASS, 2.5, .4, b, .5);
        } else {
            static const double t[3] = { 1.75, 2, 2.5 };
            static const int8_t ap[3] = { -1, 1, 2 };
            mg_n(c, LBASS, 0, 1.6, root, .85);
            if (e > .15) { const double x = PICK(&R, t); mg_n(c, LBASS, x, .9, mg_nearest(root + 7, pcs, np, 0), .66); }
            if (e > .3 && nroot != root) { const int x = PICK(&R, ap); mg_n(c, LBASS, 3.5, .45, nroot + x, .55); }
        }
    }
    if (e > .16 && !brk) {
        if (jazz) {
            mg_pat(c, LKIT, 51, "x...x.o.x...x.o.", .6); mg_pat(c, LKIT, 44, "....x.......x...", .55);
            if (e > .45) for (i = 1; i < 4; i++) if (mg_ch(&R, .35)) mg_n(c, LKIT, i + .5, .2, 38, .3);
            mg_pat(c, LKIT, 36, "o...o...o...o...", .55);
            if (e > .6 && mg_ch(&R, .4)) mg_n(c, LKIT, 2.5, .2, 36, .7);
        } else {
            mg_pat(c, LKIT, 36, c->u.l.k, .95);
            (void)mg_f(&R);
            mg_pat(c, LKIT, e < .35 ? 37 : 38, "....X.......X..7", .8);
            mg_pat(c, LKIT, 42, e > .5 ? "x.xox.x.x.xox.xo" : "x.x.x.x.x.x.x.x.", .48);
            if (mg_ch(&R, .35)) mg_n(c, LKIT, 3.5, .4, 46, .42);
        }
        static const int8_t f[4] = { 38, 38, 45, 41 };
        if (c->lastbar && e > .3) for (i = 0; i < 4; i++) if (mg_ch(&R, .7)) mg_n(c, LKIT, 3 + i * .25, .2, f[i], .42 + i * .1);
        if (c->first && e > .4) mg_n(c, LKIT, 0, 2, 49, .4);
    }
    /* the tune: a phrase and its answer */
    const int say = sb % 4 < 2 || k == MGK_SOLO;
    if (k != MGK_INTRO && e > .2 && say) {
        mg_pnote  q[16];
        const int n = mg_play(c, T, q);
        c->inth = 1;
        for (i = 0; i < n; i++) {
            const double t = q[i].t, d = q[i].d;
            if (q[i].orn < .12 && !q[i].strong) continue;
            mg_n(c, LMEL, t, d * .92, q[i].p, q[i].strong ? .72 : .6);
            if (q[i].orn > .72 && d >= .5) mg_n(c, LMEL, t - .08 < 0 ? t : t - .08, .09, q[i].p - 1, .4);
            mg_pb(c, LMEL, t, 0);
            if (d >= 1.5) mg_ramp(c, LMEL, 1, t + .4, t + d, 0, 70, 4, 0); else mg_cc(c, LMEL, t, 1, 0);
        }
        c->inth = 0;
    }
    if (e > .32 && !say && !brk) {
        static const double st[3] = { .5, .75, .5 };
        double    t = mg_idx(&R, 2) ? 1 : .5;
        const int up = mg_ch(&R, .5) ? 1 : -1;
        for (i = 0; i < mg_i(&R, 2, 4); i++) { mg_n(c, LANS, t, 1.2, mg_nearest(T + 5 + up * i * 3, pcs, np, 0), .55); t += PICK(&R, st); }
    }
    if ((e > .55 || ten > .65 || brk) && (c->fresh || sb % 4 == 0)) {
        const double l = c->hold * 4;
        for (i = nv - 2; i < nv; i++) mg_n(c, LPAD, 0, l - .1, v[i] < 60 ? v[i] + 12 : v[i], .55);
        mg_ramp(c, LPAD, 11, 0, l, 60, 112, 5, 0);
    }
}

/* ==== the table ==== */

#define C_(v) .ek = MGE_CONST, .ea = (v)
#define L_(a, b) .ek = MGE_LIN, .ea = (a), .eb = (b)
#define SEC(r, n, l, b, ...) { .ru = r, .en = n, .h = l, .bars = b, __VA_ARGS__ }

static const mg_section w_form[] = {
    SEC("Вступление", "Intro", 'A', 4, L_(-.16, .14), .k = MGK_INTRO), SEC("Раздел A", "Part A", 'A', 8, C_(0)), SEC("Раздел B", "Part B", 'B', 8, C_(.07)),
    SEC("Тишина", "Quiet", 'A', 4, C_(-.2), .k = MGK_BREATH), SEC("Раздел A2", "Part A2", 'A', 8, C_(.04)), SEC("Раздел C", "Part C", 'C', 8, C_(.13)),
    SEC("Спад", "Ebb", 'B', 4, C_(-.12), .k = MGK_BREATH) };
static const mg_section a_form[] = {
    SEC("Вступление", "Intro", 'A', 8, L_(-.35, .3), .k = MGK_BUILD), SEC("Грув A", "Groove A", 'A', 8, C_(0)), SEC("Грув A+", "Groove A+", 'A', 8, C_(.1)),
    SEC("Брейк", "Break", 'B', 8, L_(-.3, .25), .k = MGK_BREAK), SEC("Дроп B", "Drop B", 'B', 16, C_(.2), .k = MGK_DROP), SEC("Грув C", "Groove C", 'C', 8, C_(.05)) };
static const mg_section s_form[] = {
    SEC("Вступление", "Intro", 'A', 8, L_(-.32, .2), .k = MGK_INTRO), SEC("Куплет", "Verse", 'A', 8, C_(-.08)), SEC("Подъём", "Lift", 'B', 8, C_(.02)),
    SEC("Припев", "Chorus", 'C', 8, C_(.2), .k = MGK_CH), SEC("Припев 2", "Chorus 2", 'C', 8, C_(.26), .k = MGK_CH), SEC("Мост", "Bridge", 'B', 8, C_(-.28), .k = MGK_BREAK) };
static const mg_section p_form[] = {
    SEC("Рождение", "Birth", 'A', 8, L_(-.25, .2)), SEC("Раздел A", "Part A", 'A', 16, C_(0)), SEC("Раздел B", "Part B", 'B', 16, C_(.12)),
    SEC("Пустота", "Void", 'C', 8, C_(-.22)), SEC("Раздел C", "Part C", 'C', 16, .ek = MGE_ARCH, .ea = .1, .eb = .12) };
static const mg_section l_form[] = {
    SEC("Вступление", "Intro", 'A', 4, C_(-.25), .k = MGK_INTRO), SEC("Раздел A", "Part A", 'A', 8, C_(0)), SEC("Раздел A2", "Part A2", 'A', 8, C_(.1)),
    SEC("Раздел B", "Part B", 'B', 8, C_(.05)), SEC("Без бита", "No beat", 'B', 4, C_(-.25), .k = MGK_BREAK), SEC("Соло", "Solo", 'A', 8, C_(.15), .k = MGK_SOLO) };

static const mg_mood w_moods[] = {
    { -.7, MG_PHRYGIAN, MG_LOCRIAN, MGPL_DARK }, { -.25, MG_PHRYGIAN, MG_PHRYGIAN, MGPL_DARK }, { .1, MG_AEOLIAN, MG_HARMONIC, MGPL_MINOR },
    { .5, MG_DORIAN, MG_DORIAN, MGPL_MID }, { 9, MG_MIXOLYDIAN, MG_LYDIAN, MGPL_LIGHT } };
static const mg_mood p_moods[] = {
    { -.4, MG_AEOLIAN, MG_PHRYGIAN, MGPL_DARK }, { .1, MG_AEOLIAN, MG_DORIAN, MGPL_MINOR }, { .5, MG_DORIAN, MG_LYDIAN, MGPL_MID }, { 9, MG_IONIAN, MG_LYDIAN, MGPL_LIGHT } };
static const mg_mood l_moods[] = {
    { -.4, MG_AEOLIAN, MG_HARMONIC, MGPL_DARK }, { .05, MG_AEOLIAN, MG_HARMONIC, MGPL_MINOR }, { .4, MG_DORIAN, MG_DORIAN, MGPL_MID }, { 9, MG_IONIAN, MG_LYDIAN, MGPL_LIGHT } };

#include "mg_progs.h" /* generated: host/mktables.mjs */

#define PG(s) { s##_dark, s##_minor, s##_mid, s##_light }, { N_OF(s##_dark), N_OF(s##_minor), N_OF(s##_mid), N_OF(s##_light) }

const mg_style mg_styles[MG_NSTYLES] = {
    { "wasteland", "Пустошь", "Wasteland",
      { "desert", "tribe", "factory", "town", "cult", "ruins", "vault" },
      { "Пустыня", "Племя", "Завод", "Городок", "Культ", "Руины", "Убежище" },
      { "Desert", "Tribe", "Factory", "Town", "Cult", "Ruins", "Vault" },
      7, .4, -.45, .45, w_moods, N_OF(w_moods), PG(wasteland), w_form, N_OF(w_form), { 0, 8, 4, 1 }, w_make, w_bar },
    { "acid", "Acid", "Acid", { "house", "techno", "trance" },
      { "Acid House", "Acid Techno", "Acid Trance" }, { "Acid House", "Acid Techno", "Acid Trance" },
      3, .6, -.25, .45, k_moods, 6, PG(acid), a_form, N_OF(a_form), { 0, 8, 4, 1 }, a_make, a_bar },
    { "synthwave", "Синтвейв", "Synthwave", { "drive", "dark", "dream", "chip" },
      { "Ночная трасса", "Darksynth", "Закат", "Чиптюн" }, { "Night drive", "Darksynth", "Sunset", "Chiptune" },
      4, .55, 0, .35, k_moods, 6, PG(synthwave), s_form, N_OF(s_form), { 2, 9, 4, 80 }, s_make, s_bar },
    { "space", "Космос", "Space", { "drift", "berlin" },
      { "Дрейф", "Берлинская школа" }, { "Drift", "Berlin school" },
      2, .3, .3, .25, p_moods, N_OF(p_moods), PG(space), p_form, N_OF(p_form), { 0, 8, 6, 60 }, p_make, p_bar },
    { "lofi", "Лоу-фай", "Lo-fi", { "study", "jazz", "rain" },
      { "Вечер", "Джаз-клуб", "Дождь" }, { "Evening", "Jazz club", "Rain" },
      3, .4, .25, .2, l_moods, N_OF(l_moods), PG(lofi), l_form, N_OF(l_form), { 1, 8, 5, 70 }, l_make, l_bar },
};
