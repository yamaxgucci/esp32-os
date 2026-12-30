/* pno - keys, pedal, tables.  See pno.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "pno_int.h"

#include "wt_math.h"

#define FREE_FROM 90 /* keys from here on have no dampers */
#define LOW (1.0f / 45000)

#ifdef PNO_TIME
uint32_t pno_time[8], pno_top[8], pno_low[8]; /* room for tones, bloom, answers, tones, transform, blows, room */
#endif
static void zero(void *a, uint32_t n) { uint32_t *w = a; for (n /= 4; n; n--) *w++ = 0; }

int pno_good(const void *data, uint32_t bytes)
{
    const pno_head *h = data;
    if (bytes < sizeof *h || h->magic != PNO_MAGIC || h->words != bytes / 4 || !h->zones || h->zones > 88) return 0;
    uint32_t        s = 0;
    pno_word       *w = data;
    for (uint32_t i = sizeof *h / 4; i < h->words; i++) s = (s << 1 | s >> 31) ^ w[i];
    return s == h->sum;
}

static float bessel(float x) /* I0 */
{
    static const float k[16] = { 1, .25f, .11111111f, .0625f, .04f, .027777778f, .020408163f, .015625f, .012345679f, .01f, .0082644628f, .0069444444f, .0059171598f, .0051020408f, .0044444444f, .00390625f };
    float s = 1, t = 1;
    x *= x * .25f;
    for (int i = 0; i < 16; i++) { t *= x * k[i]; s += t; }
    return s;
}
static void tables(pno *p)
{
    /* A tone at a place between bins: five of them by this window, and what it
     * does to the sound in time is taken out again by `post`.  Good to -60 dB. */
    for (int r = 0; r < PNO_ROWS; r++) for (int i = 0; i < PNO_W; i++) {
        const float x = ((float)(i - 2) - ((float)r + .5f) * (1.0f / PNO_ROWS) + .5f) * (2.0f / PNO_W), y = 1 - x * x;
        p->kern[r][i] = y > 0 ? bessel(9.41f * wt_sqrt(y)) : 0;
    }
    for (int n = 0; n < PNO_B; n++) {
        /* the sum of cosines over all places, by turning */
        const float c = wt_sin1((float)n * (1.0f / PNO_N / 32) + .25f), s = wt_sin1((float)n * (1.0f / PNO_N / 32));
        float       a = 1, b = 0, sum = 0;
        for (int i = 0; i < PNO_W * 16; i++) { /* 32 a bin, both sides alike */
            const float x = (float)i * (1.0f / 32) * (2.0f / PNO_W), y = 1 - x * x, v = bessel(9.41f * wt_sqrt(y)) * a;
            sum += i ? 2 * v : v;
            const float t = a * c - b * s;
            b = a * s + b * c; a = t;
        }
        const float w = wt_sin1((float)n * (.25f / PNO_B) + .25f);
        p->post[n] = w * w * .5f * 32 * wt_rcp(sum);
        const float v = wt_sin1((float)n * (.25f / PNO_B) + .25f);
        p->away[n] = v * v;
    }
    for (int k = 0; k < PNO_N / 4; k++) for (int j = 0; j < 3; j++) {
        const float x = (float)(k * (j + 1)) * (1.0f / PNO_N);
        p->tw[k * 6 + j * 2] = wt_sin1(x + .25f); p->tw[k * 6 + j * 2 + 1] = wt_sin1(x);
    }
    for (int k = 0; k < PNO_N; k++) p->rev[k] = (uint16_t)((k & 3) << 7 | (k >> 2 & 3) << 5 | (k >> 4 & 3) << 3 | (k >> 6 & 3) << 1 | k >> 8);
    for (int t = 0; t < 208; t++) {
        const float f = t < 101 ? (float)t * wt_rcp(101) : (float)(t - 101) * wt_rcp(107);
        float       sum = 0;
        for (int i = 0; i < 8; i++) {
            const float x = (float)(i - 3) - f, y = 1 - x * x * (1.0f / 16);
            const float w = y > 0 ? bessel(5.5f * wt_sqrt(y)) * (wt_abs(x) < 1e-4f ? 1 : wt_sin1(x * .5f) * wt_rcp(x * 3.14159265f)) : 0;
            p->sinc[t][i] = w; sum += w;
        }
        sum = wt_rcp(sum);
        for (int i = 0; i < 8; i++) p->sinc[t][i] *= sum;
    }
    float sum = 0;
    for (int i = 0; i < 8; i++) {
        const float x = (float)i + .5f;
        p->up[i] = wt_sin1(x * .5f) * wt_rcp(x * 3.14159265f) * bessel(5.0f * wt_sqrt(1 - x * x * (1.0f / 64)));
        sum += 2 * p->up[i];
    }
    sum = wt_rcp(sum);
    for (int i = 0; i < 8; i++) p->up[i] *= sum;
}

int pno_voices(const pno *p)
{
    int n = 1;
    if (p->head->first) for (uint32_t i = p->head->first; i < p->head->zones; i++) n += p->zone[i].key <= p->zone[i - 1].key;
    return n;
}
static void nearest(pno *p)
{
    const int n = (int)p->head->zones, m = pno_voices(p) > 1 ? (int)p->head->first : n;
    for (int k = 0, z = 0; k < 88; k++) {
        while (z + 1 < m && wt_abs((float)((int)p->zone[z + 1].key - k - 21)) < wt_abs((float)((int)p->zone[z].key - k - 21))) z++;
        p->near[k] = (uint8_t)z;
        for (int i = m, v = 0; i < n && p->voice; i++) {
            const int d = (int)p->zone[i].key - k - 21;
            v += p->zone[i].key <= p->zone[i - 1].key;
            if (v == p->voice && d >= -1 && d <= 1) p->near[k] = (uint8_t)i;
        }
    }
}
void pno_voice(pno *p, int which)
{
    which = wt_clampi(which, 0, pno_voices(p) - 1);
    if (which == p->voice) return;
    p->voice = which;
    p->swap = 1;
}

void pno_init(pno *p, const void *data, pno_t *t, int nt, pno_m *m, pno_c *c, int nm, pno_hall *hall)
{
    zero(p, sizeof *p);
    p->data = data; p->head = data;
    p->zone = (const pno_zone *)(p->head + 1);
    p->tone = (pno_word *)(p->zone + p->head->zones);
    p->mode = (const pno_mode *)(p->tone + 2 * p->head->tones);
    p->t = t; p->m = m; p->c = c; p->tmax = nt; p->mmax = nm;
    p->gain = .4f; p->floor = LOW; p->lim = 1; p->seed = 1; p->answer = 1; p->strings = 16; p->least = 1e-4f; p->hall = hall;
    if (hall) zero(hall, sizeof *hall);
    for (int k = 0; k < 88; k++) p->amount[k] = k + 21 >= FREE_FROM ? 0 : 1;
    nearest(p);
    for (int k = 0; k < 160; k++) p->phase[k] = wt_sin1((float)k * (1.0f / 128));
    tables(p);
}

/* ---- dampers ---- */

/* how many times it halves in a block under a damper that lies on the string */
static float damped(int key, float f)
{
    const float t60 = key < 60 ? .55f - .3f / 39 * (float)(key - 21) : .25f - .13f / 30 * (float)(key - 60);
    const float over = f * wt_exp2((float)(69 - key) * (1.0f / 12)) * (1.0f / 440); /* which of the overtones */
    return 9.966f * PNO_B / PNO_RATE * wt_rcp(t60) * (over > 1 ? wt_exp2(.3f * wt_log2(over)) : 1);
}
static void rest(pno *p, int key) /* the damper of a key is where it should be */
{
    const int   k = key - 21;
    const float want = key >= FREE_FROM || p->held[k] ? 0 : (1 - p->lift) * (1 - p->lift) * (1 - p->lift), d = want - p->amount[k];
    if (d == 0) return;
    p->amount[k] = want;
    pno_c *m = p->c;
    for (int i = 0; i < p->nt; m += p->t[i].n, i++) if (p->t[i].key == key) {
        const float g = wt_exp2(-d * p->t[i].damp);
        for (int j = 0; j < p->t[i].n; j++) { m[j].cr *= g; m[j].ci *= g; }
    }
}
void pno_off(pno *p, int key) { if (key >= 21 && key <= 108) { p->held[key - 21] = 0; rest(p, key); if (p->pad) pno_pad_off(p->pad, key); } }
void pno_pedal(pno *p, float lift)
{
    p->lift = wt_clamp(lift, 0, 1);
    if (p->pad) p->pad->lift = p->lift;
    /* all of them: a string that was not struck is asked by its damper too, whether it answers */
    float d[88];
    for (int k = 0; k < 88; k++) {
        const float want = k + 21 >= FREE_FROM || p->held[k] ? 0 : (1 - p->lift) * (1 - p->lift) * (1 - p->lift);
        d[k] = want - p->amount[k];
        p->amount[k] = want;
    }
    pno_c *m = p->c;
    for (int i = 0; i < p->nt; m += p->t[i].n, i++) if (d[p->t[i].key - 21] != 0) {
        const float g = wt_exp2(-d[p->t[i].key - 21] * p->t[i].damp);
        for (int j = 0; j < p->t[i].n; j++) { m[j].cr *= g; m[j].ci *= g; }
    }
}
void pno_quiet(pno *p)
{
    p->lift = 0;
    if (p->pad) pno_pad_quiet(p->pad);
    for (int k = 0; k < 88; k++) p->held[k] = 0;
    for (int k = 21; k <= 108; k++) rest(p, k);
    for (int k = FREE_FROM; k <= 108; k++) { /* these have none: they are held by hand */
        pno_c *m = p->c;
        for (int i = 0; i < p->nt; m += p->t[i].n, i++) if (p->t[i].key == k) for (int j = 0; j < p->t[i].n; j++) { m[j].cr *= .6f; m[j].ci *= .6f; }
    }
}

/* ---- a blow ---- */

void pno_read(pno *p, pno_hit *h)
{
    const pno_zone *z = p->zone + h->zone;
    const int       side = p->head->bits >> 8 ? 2 : 1;
    for (int l = 0; l <= h->two; l++) {
        pno_word *const w = p->data + z->hit[h->s[l].lay];
#ifdef PNO_SMALL
        for (int i = 0; i < 9; i++) h->s[l].c[i] = pno_f(w[i]);
#else
        h->s[l].c = (const float *)w;
#endif
        h->s[l].w = w + 9 * side;
        h->s[l].acc = 0; h->s[l].left = 0;
        for (int c = 0; c < PNO_CH; c++) for (int i = 0; i < 8; i++) h->s[l].h[c][i] = 0;
    }
    for (int c = 0; c < PNO_CH; c++) for (int i = 0; i < 16; i++) h->buf[c][i] = 0;
    h->at = 0; h->phase = 0; h->have = 3;
}
void pno_on(pno *p, int key, float vel, int at)
{
    if (key < 21 || key > 108) return;
    vel = wt_clamp(vel, 1, 127);
    if (p->pad) pno_pad_on(p->pad, key, vel);
    const pno_head *hd = p->head;
    pno_hit        *h = 0;
    for (int i = 0; i < PNO_HITS; i++) if (!p->hit[i].on) { h = &p->hit[i]; break; }
    if (!h) { /* the one that is nearest to its end, and what it has left is tones already or is not missed */
        int32_t best = 0x7FFFFFFF;
        for (int i = 0; i < PNO_HITS; i++) { const int32_t left = (int32_t)p->zone[p->hit[i].zone].start - p->hit[i].out; if (left < best) { best = left; h = &p->hit[i]; } }
    }
    const int z = p->near[key - 21];
    int       l = 0;
    while (l < PNO_LAYERS - 2 && vel > pno_f(hd->vel[l + 1])) l++;
    const pno_zone *zn = p->zone + z;
    const float     u = wt_clamp((vel - pno_f(hd->vel[l])) * wt_rcp(pno_f(hd->vel[l + 1]) - pno_f(hd->vel[l])), 0, 1), a = pno_f(zn->level[l]), b = pno_f(zn->level[l + 1]);
    const float     e = wt_exp2(wt_log2(a) * (1 - u) + wt_log2(b) * u), g = wt_exp2(1.2f * wt_log2(vel * (1.0f / 124)));
    const float     w = b > a * 1.05f ? (e - a) * wt_rcp(b - a) : u;
    h->on = 1; h->key = (uint8_t)key; h->zone = (uint8_t)z; h->step = (int8_t)(key - (int)zn->key);
    h->wait = (int16_t)wt_clampi(at, 0, PNO_B - 1); h->out = 0; h->env = 1; h->vel = vel;
    h->two = 0; h->s[0].lay = l; h->s[1].lay = l + 1; h->g[0] = g; h->g[1] = 0;
    if (p->single || w < .02f || w > .98f) { if (w >= .5f) h->s[0].lay = l + 1; h->g[0] = g * e * wt_rcp(w >= .5f ? b : a); }
    else { h->two = 1; h->g[0] = g * (1 - w); h->g[1] = g * w; }
    pno_read(p, h);
    p->held[key - 21] = 1;
    rest(p, key);
}
/* Where the tones of a string are among all that sound: looked for once a
 * string, not once a tone. */
static void find(pno *p, int key)
{
    if (p->whose == key) return;
    for (int i = 0; i < 256; i++) p->where[i][0] = 0;
    p->whose = key;
    for (int i = 0, m = 0; i < p->nt; m += p->t[i].n, i++) if (p->t[i].key == key) { p->where[p->t[i].no][0] = (uint16_t)(i + 1); p->where[p->t[i].no][1] = (uint16_t)m; }
}
static float level_of(uint32_t v) { return wt_exp2(-(float)(v >> 7) * (3.0f / 16 / 6.0206f)); }
static float ratio(int step) { return step > 0 ? 107 * wt_rcp(101) : step < 0 ? 101 * wt_rcp(107) : 1; }

/* A tone of a string gets (ar, ai) more in each of its modes, as they are at
 * the end of this block.  It is made if it does not sound. */
static void give(pno *p, int key, const pno_zone *z, float r, uint32_t i, const pno_mode *q, int n, const float (*a)[2], const float *decay, float least)
{
    const float f0 = pno_f(p->tone[(z->tone + i) * 2]), place = f0 * r * ((float)PNO_N / PNO_RATE), at = wt_floor(place + .5f);
    find(p, key);
    const int   add = p->where[i][0] != 0;
    const int   place_m = add ? p->where[i][1] : p->nm;
    pno_m      *m = p->m + place_m;
    pno_c      *c = p->c + place_m;
    const float hz = f0 * r;
    /* what is heard best is kept longest */
    const int   ear = hz < 100 ? 4 : hz < 200 ? 8 : hz < 1200 ? 16 : hz < 5000 ? 32 : 16;
    if (!add) {
        float size = 0;
        for (int j = 0; j < n; j++) size += wt_abs(a[j][0]) + wt_abs(a[j][1]);
        if (size * (float)ear < least * 16 || p->nt >= p->tmax || p->nm + n > p->mmax || place > PNO_N / 2 - 8) return;
        const float dp = damped(key, hz);
        p->where[i][0] = (uint16_t)(p->nt + 1); p->where[i][1] = (uint16_t)p->nm;
        p->t[p->nt++] = (pno_t){ (uint8_t)key, (uint8_t)n, (uint8_t)ear, (uint8_t)i, (int16_t)((int)at - 2), (uint16_t)wt_clampi((int)((place - at + .5f) * PNO_ROWS), 0, PNO_ROWS - 1), dp, hz };
        p->nm += n;
        const float lie = wt_exp2(-p->amount[key - 21] * dp), t = r * ((float)PNO_B / PNO_RATE);
        for (int j = 0; j < n; j++, q++) {
            const float fm = f0 + (float)(int16_t)(q->df_decay & 0xFFFF) * (1.0f / 256), s = decay ? decay[j] : wt_exp2(((float)(q->df_decay >> 16) - 16384) * (1.0f / 2048));
            const float e = wt_exp2(-s * t * 1.4426950f) * lie;
            const uint32_t side = q->side;
            m[j] = (pno_m){ 0, 0 };
            c[j] = (pno_c){ e * wt_sin1(fm * t + .25f), e * wt_sin1(fm * t), (int8_t)side, (int8_t)(side >> 8), (int8_t)(side >> 16), (int8_t)(side >> 24) };
        }
    }
    for (int j = 0; j < n; j++) { /* pno_tones turns it before it is used, so it is put a frame back */
        const float cr = c[j].cr, ci = c[j].ci, o = wt_rcp(cr * cr + ci * ci);
        m[j].zr += (a[j][0] * cr + a[j][1] * ci) * o; m[j].zi += (a[j][1] * cr - a[j][0] * ci) * o;
    }
}
/* When there is no place for all, the quietest go: which is so quiet that the
 * rest fits in `most`.  Said in the units of p->floor. */
static float crowd(const pno *p, int most)
{
    int k = 0, sum = 0;
    while (k < PNO_LOUD && sum + p->hist[k] <= most) sum += p->hist[k++];
    if (k == PNO_LOUD) return 0;
    const wt_bits b = { .u = (uint32_t)((133 << 1) + 1 - k) << 22 }; /* the upper end of step k: see pno_tones */
    return b.f * (1.0f / 16);
}
/* Its tones begin: `out` samples after the blow, as loud as they are by then.
 * What still sounds of that string from before is added to, so a key struck
 * again and again under the pedal costs no more than once. */
static void bloom(pno *p, const pno_hit *h, float least)
{
    const pno_zone *z = p->zone + h->zone;
    const float     r = ratio(h->step), past = ((float)h->out * r - (float)z->start) * (1.0f / PNO_RATE); /* seconds of the recording */
    const pno_mode *q = p->mode + z->mode;
    for (uint32_t i = 0; i < z->ntone; i++) {
        const float f0 = pno_f(p->tone[(z->tone + i) * 2]);
        const int   n = (int)p->tone[(z->tone + i) * 2 + 1];
        float       a[4][2], decay[4];
        for (int j = 0; j < n; j++) {
            const float fm = f0 + (float)(int16_t)(q[j].df_decay & 0xFFFF) * (1.0f / 256), s = decay[j] = wt_exp2(((float)(q[j].df_decay >> 16) - 16384) * (1.0f / 2048));
            float       ar = 0, ai = 0;
            for (int l = 0; l <= h->two; l++) {
                const int      y = h->s[l].lay;
                const uint32_t v = q[j].amp[y >> 1] >> (y & 1 ? 16 : 0) & 0xFFFF;
                const float    b = level_of(v) * h->g[l], *x = p->phase + (v & 127);
                ar += b * x[32]; ai += b * x[0];
            }
            const float turn = fm * past, e = wt_exp2(-s * past * 1.4426950f) * h->env, c = wt_sin1(turn + .25f) * e, d = wt_sin1(turn) * e;
            a[j][0] = ar * c - ai * d; a[j][1] = ar * d + ai * c;
        }
        give(p, h->key, z, r, i, q, n, (const float (*)[2])a, decay, least);
        q += n;
    }
}
/* Strings without a damper answer a struck one where their tones and its lie
 * close: a weak spring between them at the bridge, that drives tone 2 by tone
 * 1 from now on.  Of the two parts of what follows one goes with the string
 * that drives and is not missed; the other is what stays:
 *     a1 * spring / (p2 - p1)
 * Some strings are asked in each block, so a chord does not cost all at once. */
#define SPRING .06f  /* all that answers lies some 23 dB under the note in its first second, and outlives it at the top */
#define FAINT  5e-4f /* of all that sounds: what is weaker nobody hears, and it would be half of the strings */
#define PULLS (PNO_N / 2)
static void answers(pno *p)
{
    int left = p->answer > 0 ? p->strings : 0;
    /* what drives: the tones of the string that was struck, gathered once; p->z is not in use yet */
    struct pull { float hz, x, y, spare; } *const pull = (struct pull *)(void *)p->z;
    const float least = wt_max(wt_max(p->floor * 3, 1e-4f), p->loud * FAINT);
    for (int w = 0; w < PNO_HITS && left; w++) { int np = -1; while (p->ring[w].key && left) {
        const int key = p->ring[w].next++, from = p->ring[w].key;
        if (key >= FREE_FROM) { p->ring[w].key = 0; break; }
        if (key == from || p->amount[key - 21] > .3f) continue;
        left--;
        if (np < 0) {
            const pno_m *m = p->m;
            np = 0;
            for (int k = 0; k < p->nt && np < PULLS; m += p->t[k].n, k++) if (p->t[k].key == from) { /* it rises, as do the tones of the other */
                float x = 0, y = 0;
                for (int j = 0; j < p->t[k].n; j++) { x += m[j].zr; y += m[j].zi; }
                if (wt_abs(x) + wt_abs(y) >= least) { pull[np].hz = p->t[k].hz; pull[np].x = x; pull[np++].y = y; }
            }
        }
        if (!np) { p->ring[w].key = 0; break; }
        const pno_zone *z = p->zone + p->near[key - 21];
        const float     r = ratio(key - (int)z->key);
        pno_word       *tn = p->tone + z->tone * 2;
        const pno_mode *q = p->mode + z->mode;
        uint32_t        i = 0;
        for (int k = 0; k < np; k++) {
            const float f1 = pull[k].hz, x = pull[k].x, y = pull[k].y;
            while (i < z->ntone && pno_f(tn[i * 2]) * r < f1 - 12) q += (int)tn[i * 2 + 1], i++;
            const pno_mode *e = q;
            for (uint32_t g = i; g < z->ntone && pno_f(tn[g * 2]) * r < f1 + 12; e += (int)tn[g * 2 + 1], g++) {
                const float d = 6.2831853f * (pno_f(tn[g * 2]) * r - f1), o = SPRING * p->answer * wt_rcp(d * d + 6);
                const int   n = (int)tn[g * 2 + 1];
                /* 1 / (j d + 2.4), into the first of its modes */
                float a[4][2] = { { (x * 2.4f + y * d) * o, (y * 2.4f - x * d) * o } };
                if (wt_abs(a[0][0]) + wt_abs(a[0][1]) < least) continue;
                give(p, key, z, r, g, e, n, (const float (*)[2])a, 0, least);
            }
        }
    } }
}

void pno_block(pno *p, float out[PNO_B][PNO_CH])
{
    float (*const mix)[PNO_CH] = out;
    p->whose = 0; /* pno_tones has moved them */
    /* those whose tones begin with the frame at the end of this block */
    uint8_t fade[PNO_HITS];
    for (int i = 0; i < PNO_HITS; i++) {
        pno_hit *h = &p->hit[i];
        fade[i] = 0;
        if (!h->on) continue;
        const float r = ratio(h->step);
        if ((float)h->out * r >= (float)p->zone[h->zone].start) fade[i] = 1;
       
    }
    TIC;
    p->floor = wt_max(LOW, p->loud * p->least);
    /* Room is made a block ahead, by the pass that turns the tones anyway:
     * its floor is so high that those of the next block will fit. */
    int need = 0, now = 0;
    for (int i = 0; i < PNO_HITS; i++) if (p->hit[i].on) {
        const pno_hit *h = &p->hit[i];
        const int      z = h->zone, n = (int)((z + 1 < (int)p->head->zones ? p->zone[z + 1].mode : p->head->modes) - p->zone[z].mode);
        if (fade[i]) now += n;
        else if ((float)(h->out + PNO_B - h->wait) * ratio(h->step) >= (float)p->zone[z].start) need += n;
    }
    const float least = now > p->mmax * 2 / 3 ? wt_max(p->floor, 1e-3f) : p->floor; /* not all of theirs: the last of a chord is worth as much as its first */
    if (need && p->nm + now + need > p->mmax) {
        const float c = crowd(p, p->mmax - now - (need < p->mmax * 2 / 3 ? need : p->mmax * 2 / 3));
        if (c > p->floor) p->floor = c;
    }
    TOC(0);
    float ends[PNO_HITS];
    for (int i = 0; i < PNO_HITS; i++) if (p->hit[i].on) {
        pno_hit *h = &p->hit[i];
        const float d = p->amount[h->key - 21];
        ends[i] = d > 0 ? h->env * wt_exp2(-d * damped(h->key, 0)) : h->env;
        if (fade[i]) { const int32_t o = h->out; const float e = h->env; h->out += PNO_B - h->wait; h->env = ends[i]; bloom(p, h, least); h->out = o; h->env = e;
            int w = 0; /* the oldest gives way: it has asked most of them */
            for (int k = 0; k < PNO_HITS; k++) { if (!p->ring[k].key) { w = k; break; } if (p->ring[k].next > p->ring[w].next) w = k; }
            p->ring[w].key = h->key; p->ring[w].next = 21; }
    }
    TOC(1);
    answers(p);
    TOC(2);
    zero(p->z, sizeof p->z);
    pno_tones(p);
    TOC(3);
    pno_window(p, mix);
    TOC(4);
    for (int i = 0; i < PNO_HITS; i++) if (p->hit[i].on) {
        pno_hit *h = &p->hit[i];
        pno_blow(p, h, mix, h->env, ends[i], fade[i]);
        h->env = ends[i];
        if (fade[i] || h->env < LOW) h->on = 0;
    }
    TOC(5);
    if (p->pad) pno_pad_mix(p->pad, mix);
#if PNO_CH == 2
    if (p->hall && p->room > 0) pno_room(p->hall, mix, p->room, p->z[0]);
#endif
    TOC(6);
    p->nhit = 0;
    for (int i = 0; i < PNO_HITS; i++) p->nhit += p->hit[i].on;
}

int pno_strings(const pno *p)
{
    uint8_t seen[88] = { 0 };
    int     n = 0;
    for (int i = 0; i < p->nt; i++) seen[p->t[i].key - 21] = 1;
    for (int i = 0; i < PNO_HITS; i++) if (p->hit[i].on) seen[p->hit[i].key - 21] = 1;
    for (int i = 0; i < 88; i++) n += seen[i];
    return n;
}

static int16_t whole(float x, uint32_t *seed) /* with noise of a step, so that a quiet end does not crumble */
{
    const uint32_t r = wt_rand(seed);
    x = x * 32767 + (float)((int32_t)(r & 0xFFFF) - (int32_t)(r >> 16)) * (1.0f / 65536);
    /* above .8 it bends instead of breaking */
    const float a = wt_abs(x);
    if (a > 26000) { const float o = (a - 26000) * (1.0f / 6700); const float y = 26000 + 6700 * wt_tanh(o); x = x < 0 ? -y : y; }
    return (int16_t)wt_floor(x + .5f);
}
void pno_render(pno *p, int16_t *out, int twice)
{
    float (*const in)[PNO_CH] = p->mix;
    for (int i = 0; i < 16; i++) for (int c = 0; c < PNO_CH; c++) in[i][c] = in[PNO_B + i][c];
    pno_block(p, in + 16);
    float       top = 0;
    const float tilt = p->bright > 0 ? p->bright : p->bright * .75f; /* above 1.2 kHz: from -12 to +6 dB */
    for (int c = 0; c < PNO_CH; c++) {
        float l = p->low[c];
        for (int i = 0; i < PNO_B; i++) {
            float x = in[16 + i][c];
            l += (x - l) * .29f;
            if (tilt != 0) in[16 + i][c] = x += (x - l) * tilt;
            const float a = __builtin_fabsf(x);
            if (a > top) top = a;
        }
        p->low[c] = l;
    }
    top *= p->gain;
    /* louder than fits: turned down within the block, and back up over a second */
    const float to = top > .9f ? .9f * wt_rcp(top) : 1, g0 = p->lim * p->gain;
    p->lim = to < p->lim ? to : p->lim + (to - p->lim) * .01f;
    const int   swap = p->swap; /* another piano: out, and in again */
    const float d = (swap == 1 ? -g0 : swap == 2 ? p->lim * p->gain : p->lim * p->gain - g0) * (1.0f / PNO_B);
    float       g = swap == 2 ? 0 : g0;
    for (int i = 0; i < PNO_B; i++, g += d) {
        for (int c = 0; c < 2; c++) {
            const float *x = &in[8 + i][c < PNO_CH ? c : 0];
            if (!twice) { out[i * 2 + c] = whole(*x * g, &p->seed); continue; }
            float y = 0;
            for (int k = 0; k < 8; k++) y += p->up[k] * (x[-k * PNO_CH] + x[(k + 1) * PNO_CH]);
            out[i * 4 + c] = whole(*x * g, &p->seed); out[i * 4 + 2 + c] = whole(y * g, &p->seed);
        }
    }
    p->swap = 0;
    if (swap != 1) return;
    p->nt = p->nm = p->nhit = 0; p->whose = 0; p->loud = 0;
    for (int i = 0; i < PNO_HITS; i++) { p->hit[i].on = 0; p->ring[i].key = 0; }
    for (int i = 0; i < PNO_B; i++) for (int c = 0; c < PNO_CH; c++) p->tail[i][c] = 0;
    nearest(p);
    p->swap = 2;
}
