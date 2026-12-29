/*
 * pno_pad - a pad that sounds under the piano, from the same keys and pedal.
 *
 * Meant to be cheap: a string is two saws a little out of tune, read from a
 * table without what would fold back, one leaning to each side; one filter for
 * all of them; nothing is worked out per sample but the reading and the filter.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "pno_int.h"
#include "wt_math.h"

#define T PNO_PAD_T
#define BLOCK ((float)PNO_B / PNO_RATE)

void pno_pad_init(pno_pad *q)
{
    uint8_t *z = (uint8_t *)q;
    for (unsigned i = 0; i < sizeof *q; i++) z[i] = 0;
    q->cut = .5f; q->attack = .5f; q->release = .8f;
    q->at_cut = q->cut;
    for (int l = 0, n = T / 8; l < PNO_PAD_L; l++, n /= 2) for (int i = 0; i < T; i++) {
        float x = 0;
        for (int k = 1; k <= n; k++) { /* the last ones lower: it does not ring */
            const float w = (float)k * wt_rcp((float)(n + 1));
            x += wt_sin1((float)(k * i % T) * (1.0f / T)) * wt_rcp((float)k) * (1 - w * w);
        }
        q->t[l][i] = (int16_t)(x * 15000);
    }
}
void pno_pad_on(pno_pad *q, int key, float vel)
{
    if (q->level <= 0) return;
    pno_padv *v = 0;
    for (int i = 0; i < PNO_PADS; i++) if (q->v[i].key == key) v = &q->v[i];
    for (int i = 0; i < PNO_PADS && !v; i++) if (!q->v[i].key) { v = &q->v[i]; v->x = 0; }
    if (!v) { /* the quietest, and of those that are held only when there is no other */
        float best = 9;
        for (int i = 0; i < PNO_PADS; i++) { const float x = q->v[i].x + (q->v[i].held ? 2 : 0); if (x < best) { best = x; v = &q->v[i]; } }
        v->x *= .3f;
    }
    const float hz = 440 * wt_exp2((float)(key - 69) * (1.0f / 12));
    int         l = 0;
    for (float top = PNO_RATE * .45f / (T / 8); l < PNO_PAD_L - 1 && hz > top; top *= 2) l++;
    v->tab = (uint8_t)l;
    v->step = hz * (4294967296.0f / PNO_RATE);
    if (v->key != key) { v->ph[1] = v->ph[0] + 0x55555555u; v->slow = (float)(key * 37 % 64) * (1.0f / 64); }
    v->key = (uint8_t)key; v->held = 1; v->vel = .45f + .55f * vel * (1.0f / 127);
}
void pno_pad_off(pno_pad *q, int key) { for (int i = 0; i < PNO_PADS; i++) if (q->v[i].key == key) q->v[i].held = 0; }
void pno_pad_quiet(pno_pad *q) { for (int i = 0; i < PNO_PADS; i++) q->v[i].held = 0; q->lift = 0; }

void pno_pad_mix(pno_pad *q, float (*restrict out)[PNO_CH])
{
    float s[PNO_CH][PNO_B];
    int   any = 0;
    const float up = BLOCK * wt_rcp(wt_max(q->attack, .005f)), down = BLOCK * wt_rcp(wt_max(q->release, .02f));
    const float lv = q->at_level + (q->level - q->at_level) * .25f, l0 = q->at_level;
    q->at_level = q->level <= 0 && lv < 1e-4f ? 0 : lv;
    for (int i = 0; i < PNO_PADS; i++) {
        pno_padv *v = &q->v[i];
        if (!v->key) continue;
        const float x0 = v->x, to = v->held || q->lift > .5f ? x0 + up : x0 - down;
        v->x = wt_clamp(to, 0, 1);
        if ((v->x <= 0 && x0 <= 0) || (q->level <= 0 && lv < 1e-4f)) { v->key = 0; continue; }
        if (!any++) for (int c = 0; c < PNO_CH; c++) for (int n = 0; n < PNO_B; n++) s[c][n] = 0;
        /* from quiet to loud as an ear would have it */
        const float g0 = x0 * x0 * v->vel * l0, g1 = v->x * v->x * v->vel * lv;
        v->slow += BLOCK * (.31f + .03f * (float)i); if (v->slow >= 1) v->slow -= 1;
        const float wave = wt_sin1(v->slow) * .0011f;
        const int16_t *restrict t = q->t[v->tab];
        for (int o = 0; o < 2; o++) {
            float *restrict to_ = s[PNO_CH == 2 ? o : 0];
            const uint32_t  d = (uint32_t)(v->step * (o ? 1.0029f - wave : .9971f + wave));
            uint32_t        ph = v->ph[o];
            const float     part = (PNO_CH == 1 && o ? .55f : 1) * (1.0f / 32768); /* into one speaker: two as loud would silence one another now and then */
            float           g = g0 * part;
            const float     dg = (g1 - g0) * part * (1.0f / PNO_B);
            for (int n = 0; n < PNO_B; n++, ph += d, g += dg) {
                const uint32_t k = ph >> (32 - PNO_PAD_BITS);
                const int32_t  a = t[k], b = t[(k + 1) & (T - 1)];
                to_[n] += (float)(a + ((b - a) * (int32_t)(ph >> (32 - PNO_PAD_BITS - 12) & 4095) >> 12)) * g;
            }
            v->ph[o] = ph;
        }
    }
    q->sounds = any;
    if (!any && q->rest <= 0) return;
    if (!any) for (int c = 0; c < PNO_CH; c++) for (int n = 0; n < PNO_B; n++) s[c][n] = 0;
    q->rest = any ? 8 : q->rest - 1; /* the filter runs out */
    /* 12 dB an octave from 120 Hz to 8 kHz, a little raised at the corner */
    q->at_cut += (q->cut - q->at_cut) * .15f;
    const float w = wt_min(120 * wt_exp2(6.06f * q->at_cut), 8000) * (.5f / PNO_RATE);
    const float g = wt_sin1(w) * wt_rcp(wt_sin1(w + .25f)), r = 1.1f, h = wt_rcp(1 + g * (g + r));
    for (int c = 0; c < PNO_CH; c++) {
        float a = q->a[c], b = q->b[c];
        for (int n = 0; n < PNO_B; n++) {
            const float e = s[c][n] - b, band = (a + g * e) * h, low = b + g * band;
            a = 2 * band - a; b = 2 * low - b;
            s[c][n] = low;
        }
        q->a[c] = wt_abs(a) < 1e-12f ? 0 : a; q->b[c] = wt_abs(b) < 1e-12f ? 0 : b;
    }
#if PNO_CH == 2
    for (int n = 0; n < PNO_B; n++) { out[n][0] += s[0][n] + .3f * s[1][n]; out[n][1] += s[1][n] + .3f * s[0][n]; }
#else
    for (int n = 0; n < PNO_B; n++) out[n][0] += .65f * s[0][n];
#endif
}
