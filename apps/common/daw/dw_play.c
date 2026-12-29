/*
 * QUILT's engine - a track's sound: its voices, its audio, its effect.  One
 * thread takes a whole track; nothing of a track is touched by two.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw_i.h"
#include "dw_math.h"
#include <string.h>

#define FENCE() __sync_synchronize()

/* 1 ms at 0, 8 s at 127 */
static float ms_of(int v) { return dw_exp2((float)v * (13.0f / 127)); }
static float fall(const dw *d, float ms) { return dw_exp2(-(float)DW_B * d->per * 1000.0f * 6.0f * dw_rcp(ms)); } /* 36 dB in that time */

/* ---- one block of a voice --------------------------------------------------------- */

/* An envelope a block on; it rises straight and falls as things do. */
static float env(const dw *d, float e, uint8_t *st, int gate, int a, int dc, int s, float rel)
{
    if (!gate) return e * rel;
    if (*st == 0) {
        e += (float)DW_B * d->per * 1000.0f * dw_rcp(ms_of(a));
        if (e < 1) return e;
        *st = 1;
        return 1;
    }
    const float to = (float)s * (1.0f / 127);
    return to + (e - to) * fall(d, ms_of(dc));
}
typedef struct { float cut, pitch, pw; } moved;
static moved lfo(dw *d, dw_tstate *t, dw_voice *v)
{
    const uint8_t *p = t->p;
    moved          m = { 0, 0, 0 };
    v->lfo += dw_exp2((float)p[DP_LRATE] * (9.0f / 127) - 4.0f) * (float)DW_B * d->per; /* .06 to 32 Hz */
    if (v->lfo >= 1) { v->lfo -= 1; v->lsh = dw_rand1(&v->rnd); }
    float x;
    switch (p[DP_LWAVE]) {
    case 1: x = 1 - 2 * v->lfo; break;
    case 2: x = v->lfo < .5f ? 1 : -1; break;
    case 3: x = v->lsh; break;
    default: x = v->lfo < .25f ? 4 * v->lfo : v->lfo < .75f ? 2 - 4 * v->lfo : 4 * v->lfo - 4; break;
    }
    const float a = (float)p[DP_LPIT] * (1.0f / 127);
    m.pitch = x * (a * a * 12 + t->wheel * .5f);
    m.cut = x * (float)p[DP_LCUT] * (4.0f / 127);
    m.pw = x * (float)p[DP_LPW] * (.45f / 127);
    return m;
}
/* o: the voice's n frames, before its loudness; the filter and the loudness of both kinds */
static void shape(dw *d, dw_tstate *t, dw_voice *v, float *o, int n, moved m)
{
    const uint8_t *p = t->p;
    const int      gate = v->on == 2, open = v->kind == DK_PCM && p[DP_CUT] == 127 && p[DP_FTYPE] < 2 && p[DP_LCUT] == 0;
    const float    was = v->g;
    v->fe = env(d, v->fe, &v->fst, gate, p[DP_FA], p[DP_FD], p[DP_FS], fall(d, ms_of(p[DP_FR])));
    if (!open) {
        const float vel = (float)(v->vel - 100) * (1.0f / 27) * (float)p[DP_VELF] * (1.0f / 127);
        const float oct = t->cut * (10.0f / 127) + v->fe * (float)(p[DP_FENV] - 64) * (8.0f / 63) + m.cut + vel + (v->k - 60) * (1.0f / 12) * (float)p[DP_KEYT] * (1.0f / 127);
        const float w = dw_clamp(20.0f * dw_exp2(oct) * d->per, .0005f, .45f), g = dw_tanpi(w), r = t->res * (1.0f / 127);
        const int   ty = p[DP_FTYPE];
        const float drive = p[DP_DRV] ? 1.0f + (float)p[DP_DRV] * (5.0f / 127) : 0;
        if (ty == 0) { /* two in a row: the first dull, the second rings */
            dwi_svf(o, n, v->z, g, 1.6f - .5f * r, 0, drive);
            dwi_svf(o, n, v->z + 2, g, 1.0f - .93f * r, 0, 0);
        } else dwi_svf(o, n, v->z, g, 1.6f - 1.52f * r, ty == 1 ? 0 : ty == 2 ? 1 : 2, drive);
        if (drive > 0) dwi_ramp(o, n, dw_rcp(.6f + .4f * drive), dw_rcp(.6f + .4f * drive));
    }
    v->ae = env(d, v->ae, &v->ast, gate, p[DP_AA], p[DP_AD], p[DP_AS], v->rel > 0 ? v->rel : fall(d, ms_of(p[DP_AR])));
    float to = v->ae * v->gain;
    if (v->on == 4) to = 0;
    dwi_ramp(o, n, was, to);
    v->g = to;
}
void dwi_va(dw *d, dw_tstate *t, dw_voice *v, float *o, int n)
{
    const uint8_t *p = t->p;
    const moved    m = lfo(d, t, v);
    if (v->k != v->kt) { const float k = p[DP_GLIDE] ? fall(d, ms_of(p[DP_GLIDE]) * 2) : 0; v->k = v->kt + (v->k - v->kt) * k; if (dw_abs(v->k - v->kt) < .01f) v->k = v->kt; }
    const float k = v->k + (float)(p[DP_OCT] - 2) * 12 + t->bend * 2 + m.pitch;
    const float w1 = dw_min(.45f, 440.0f * d->per * dw_exp2((k - 69) * (1.0f / 12)));
    const float cents = (float)(p[DP_FINE] - 64) * (1.0f / 63), semi = (float)(p[DP_SEMI] - 24);
    const float w2 = dw_min(.45f, w1 * dw_exp2(semi * (1.0f / 12) + cents * (.5f / 12)));
    const float mix = t->mix * (1.0f / 127), a = .34f * (1 - mix), b = .34f * mix;
    const float pw = dw_clamp(.5f + t->pw * (.45f / 63) + m.pw, .04f, .96f), pw0 = v->last > 0 ? v->last : pw;
    v->last = pw;
    memset(o, 0, (size_t)n * sizeof *o);
    if (a > 0) {
        if (p[DP_W1] == 4) { /* three saws, as far apart as the second wave is */
            const float e = dw_exp2((dw_abs(cents) + .06f) * (.35f / 12)), ie = dw_rcp(e);
            v->ph[0] = dwi_osc(0, o, n, v->ph[0], w1, a * .62f, a * .62f, 0, 0);
            v->ph[2] = dwi_osc(0, o, n, v->ph[2], dw_min(.45f, w1 * e), a * .62f, a * .62f, 0, 0);
            v->ph[3] = dwi_osc(0, o, n, v->ph[3], w1 * ie, a * .62f, a * .62f, 0, 0);
        } else v->ph[0] = dwi_osc(p[DP_W1], o, n, v->ph[0], w1, a, a, pw0, pw);
    }
    if (b > 0) v->ph[1] = dwi_osc(p[DP_W2], o, n, v->ph[1], w2, b, b, pw0, pw);
    if (p[DP_SUB]) { const float g = (float)p[DP_SUB] * (.34f / 127); v->nz = dwi_osc(2, o, n, v->nz, w1 * .5f, g, g, 0, 0); }
    if (p[DP_NOISE]) dwi_noise(o, n, (float)p[DP_NOISE] * (float)p[DP_NOISE] * (.4f / 16129), &v->rnd);
    shape(d, t, v, o, n, m);
}
void dwi_pcm(dw *d, dw_tstate *t, dw_voice *v, float *o, int n)
{
    const uint8_t *p = t->p;
    const moved    m = lfo(d, t, v);
    if (v->k != v->kt) { const float k = p[DP_GLIDE] ? fall(d, ms_of(p[DP_GLIDE]) * 2) : 0; v->k = v->kt + (v->k - v->kt) * k; }
    const float k = v->k - (float)v->zn->root + (float)(p[DP_OCT] - 2) * 12 + (float)(p[DP_SEMI] - 24) + (float)(p[DP_FINE] - 70) * (.5f / 63) + t->bend * 2 + m.pitch;
    const float step = dw_clamp(v->zn->ratio * dw_exp2(k * (1.0f / 12)), .001f, 64.0f);
    const int   got = dwi_sample(v, o, n, (uint32_t)(step * 65536.0f + .5f));
    for (int i = got; i < n; i++) o[i] = 0;
    shape(d, t, v, o, n, m);
    if (got < n) v->on = 0;
}

/* ---- audio ------------------------------------------------------------------------------ */

static const dw_head *head_of(const dw *d, uint32_t file, uint32_t from)
{
    for (int i = 0; i < d->nhead; i++) if (d->head[i].ok && d->head[i].file == file && d->head[i].from == from) return &d->head[i];
    return NULL;
}
static void ask(dw_stream *s, uint32_t file, uint32_t from)
{
    if (!s) return;
    s->file = file; s->from = from; s->read_to = from;
    FENCE();
    s->gen++;
}
static void begin(dw *d, dw_tstate *t, const dw_region *g, int32_t left, int off)
{
    dw_player *o = &t->pl[t->cur];
    if (o->on) { o->on = 2; if (o->left > off + DW_B) o->left = off + DW_B; }
    t->cur ^= 1;
    dw_player *p = &t->pl[t->cur];
    memset(p, 0, sizeof *p);
    p->on = 1; p->file = g->file; p->from = p->pos = g->from; p->wait = off; p->left = left; p->loop = g->loop;
    p->gt = (float)g->gain * (float)g->gain * 1e-4f;
    p->head = head_of(d, g->file, g->from);
    if (!p->head) ask(t->st[t->cur], g->file, g->from);
    else if (p->head->n >= DW_HEAD) ask(t->st[t->cur], g->file, g->from + p->head->n - 2); /* two over: the line between two points crosses the seam */
}
/* One block of a player, at most n frames from off. */
static void played(dw *d, dw_stream *s, dw_player *p, float *l, float *r, int n)
{
    if (p->wait >= n) { p->wait -= n; return; }
    int off = p->wait;
    p->wait = 0;
    while (off < n && p->on) {
        int k = n - off;
        if (p->left < k) k = p->left;
        if (k <= 0) { p->on = 0; break; }
        const float to = p->left <= 2 * DW_B ? 0 : dw_min(p->gt, p->g + p->gt * (float)k * (1.0f / DW_B)); /* no end is a step, and no beginning */
        const dw_head *h = p->head;
        const uint32_t step = d->fstep[p->file & (DW_FILES - 1)], end = d->fend[p->file & (DW_FILES - 1)];
        if (!step || p->pos + 1 >= end) { p->on = 0; break; }
        /* so many frames before a place is reached */
        #define UNTIL(place) ((int)((((uint64_t)((place) - p->pos) << 16) - p->frac + step - 1) / step))
        const int fin = UNTIL(end - 1);
        if (fin < k) k = fin;
        if (k <= 0) { p->on = 0; break; }
        if (h && p->pos + 1 < h->from + h->n) {
            const int m = UNTIL(h->from + h->n - 1);
            if (m < k) k = m;
            uint32_t at = p->pos - h->from;
            dwi_stretch(l + off, r + off, k, h->d, ~0u, &at, &p->frac, step, d->fch[p->file & (DW_FILES - 1)], &p->g, to);
            p->pos = h->from + at;
        } else {
            const uint32_t need = p->pos + ((uint32_t)k * step >> 16) + 3;
            FENCE();
            if (s && s->have == s->gen && (need <= s->filled || s->filled >= end)) {
                dwi_stretch(l + off, r + off, k, s->ring, s->cap - 1, &p->pos, &p->frac, step, 2, &p->g, to);
                FENCE();
                s->read_to = p->pos;
            } else { /* the disk is late: a hole, and the place goes on so that the beat stays */
                if (p->on == 1) d->starved += (uint32_t)k;
                p->g = 0;
                const uint64_t go = (uint64_t)step * (uint32_t)k + p->frac;
                p->pos += (uint32_t)(go >> 16); p->frac = (uint32_t)(go & 0xFFFF);
                if (s) s->read_to = p->pos;
            }
        }
        p->left -= k;
        off += k;
    }
}

/* ---- the effect of a track ----------------------------------------------------------------- */

#define LINE 2048 /* of the chorus */
static void insert(dw *d, dw_tstate *t, float *l, float *r, int n, float a, float b)
{
    float *z = t->fz;
    switch (t->p[DP_FX]) {
    case DF_DRIVE: {
        const float g = 1 + a * a * 30, out = dw_rcp(1 + a * a * 6 + a), c = .04f + b * b * .9f;
        for (int i = 0; i < n; i++) {
            z[0] += (dw_soft(l[i] * g) - z[0]) * c; z[1] += (dw_soft(r[i] * g) - z[1]) * c;
            l[i] = z[0] * out * 1.6f; r[i] = z[1] * out * 1.6f;
        }
        break;
    }
    case DF_CRUSH: { /* fewer steps of loudness, fewer of time */
        const float q = dw_exp2(12 - 9 * a), iq = dw_rcp(q), step = dw_exp2(-5 * (1 - b));
        for (int i = 0; i < n; i++) {
            t->fph += step;
            if (t->fph >= 1) { t->fph -= 1; z[0] = dw_floor(l[i] * q + .5f) * iq; z[1] = dw_floor(r[i] * q + .5f) * iq; }
            l[i] = z[0]; r[i] = z[1];
        }
        break;
    }
    case DF_CHORUS: {
        const float rate = (.1f + 2.5f * b * b) * d->per, deep = a * 4.0f * .001f * (float)d->rate, mid = .009f * (float)d->rate;
        float       d1 = mid + deep * dw_sin1(t->fph), d2 = mid + deep * dw_sin1(t->fph + .37f);
        t->fph += rate * (float)n;
        if (t->fph >= 1) t->fph -= 1;
        const float e1 = (mid + deep * dw_sin1(t->fph) - d1) * dwi_inv[n], e2 = (mid + deep * dw_sin1(t->fph + .37f) - d2) * dwi_inv[n];
        for (int i = 0; i < n; i++) {
            t->line[t->fpos & (LINE - 1)] = (int16_t)(dw_clamp((l[i] + r[i]) * .5f, -1.9f, 1.9f) * 16000);
            const float x = (float)(t->fpos & (LINE - 1)) + LINE;
            const float p1 = x - d1, p2 = x - d2;
            const int   i1 = (int)p1, i2 = (int)p2;
            const float f1 = p1 - (float)i1, f2 = p2 - (float)i2;
            const float w1 = (float)t->line[i1 & (LINE - 1)] * (1 - f1) + (float)t->line[(i1 + 1) & (LINE - 1)] * f1, w2 = (float)t->line[i2 & (LINE - 1)] * (1 - f2) + (float)t->line[(i2 + 1) & (LINE - 1)] * f2;
            l[i] = l[i] * .75f + w1 * (.6f / 16000); r[i] = r[i] * .75f + w2 * (.6f / 16000);
            d1 += e1; d2 += e2; t->fpos++;
        }
        break;
    }
    case DF_EQ: { /* amount: lows, colour: highs; 64 is flat, 12 dB each way */
        const float lo = dw_exp2((a - .504f) * 4) - 1, hi = dw_exp2((b - .504f) * 4) - 1, c1 = 250 * 6.283f * d->per, c2 = dw_min(.9f, 3000 * 6.283f * d->per);
        for (int i = 0; i < n; i++) {
            z[0] += (l[i] - z[0]) * c1; z[1] += (r[i] - z[1]) * c1; z[2] += (l[i] - z[2]) * c2; z[3] += (r[i] - z[3]) * c2;
            l[i] += z[0] * lo + (l[i] - z[2]) * hi; r[i] += z[1] * lo + (r[i] - z[3]) * hi;
        }
        break;
    }
    case DF_COMP: {
        float top = 0;
        for (int i = 0; i < n; i++) { const float x = dw_max(dw_abs(l[i]), dw_abs(r[i])); if (x > top) top = x; }
        t->fenv += (top - t->fenv) * (top > t->fenv ? .5f : dw_exp2(-3 - 5 * b)); /* colour: how slowly it lets go */
        const float at = dw_exp2(-1 - 4 * a), over = t->fenv > at ? at * dw_rcp(t->fenv) : 1; /* above `at` a fourth of what is more */
        const float s = over < 1 ? dw_exp2(.75f * dw_log2(over)) : 1, up = 1 + 2.2f * a * a, g0 = z[0] > 0 ? z[0] : up, g1 = s * up;
        dwi_ramp(l, n, g0, g1); dwi_ramp(r, n, g0, g1);
        z[0] = g1;
        break;
    }
    case DF_CHOP: case DF_PUMP: { /* by the beat; without the song by a clock of its own at the same tempo */
        static const uint8_t len[4] = { 96, 48, 24, 12 };
        const int   ch = t->p[DP_FX] == DF_CHOP, every = ch ? len[dw_clampi((int)(b * 4), 0, 3)] : DW_PPQ;
        const float per = (float)d->inc * (1.0f / 4294967296.0f) * dw_rcp((float)every), g0 = z[0] > 0 ? z[0] - 1 : 1;
        if (d->playing) t->fph = (float)((d->tick0 + (uint32_t)(((uint64_t)d->inc * (uint32_t)t->fpos) >> 32)) % (uint32_t)every) * dw_rcp((float)every);
        else { t->fph += per * (float)n; if (t->fph >= 1) t->fph -= 1; }
        const float x = t->fph, open = ch ? (x < .5f ? 1 : 0) : dw_min(1, x * (1.2f + 2 * (1 - b))), g1 = 1 - a * (1 - (ch ? open : open * open));
        const float g = g0 + dw_clamp(g1 - g0, -.35f, .35f);
        dwi_ramp(l, n, g0, g); dwi_ramp(r, n, g0, g);
        z[0] = g + 1;
        break;
    }
    default: break;
    }
}

/* ---- a track ------------------------------------------------------------------------------------ */

static void event(dw *d, int i, dw_tstate *t, const dw_ev *e, int from)
{
    const int at = e->off - from;
    switch (e->what) {
    case DE_OFF:
        for (int k = 0; k < DW_VOICES; k++) {
            dw_voice *v = &d->v[k];
            if (!v->on || v->tr != i || v->on > 2 || (e->b ? k != e->v : v->key != e->a)) continue;
            if (v->kind == DK_PCM && v->zn->flags & DZ_ONCE) continue;
            if (v->on == 1) { if (v->wait < at) v->flags |= DV_SHORT; continue; } /* it has not begun: this end belongs to one before it, or it is very short */
            v->on = 3;
        }
        break;
    case DE_KEY: {
        dw_voice *v = &d->v[e->a];
        if (!v->on || v->tr != i) break;
        v->key = e->b; v->kt = (float)e->b;
        if (!t->p[DP_GLIDE]) v->k = v->kt;
        if (e->v) { v->vel = e->v; v->gain = 0; v->fst = v->ast = 0; }
        if (v->on == 3) v->on = 2;
        break;
    }
    case DE_CUT: { dw_voice *v = &d->v[e->a]; if (v->on && v->tr == i) v->on = v->on == 1 ? 0 : 4; break; }
    case DE_REG: begin(d, t, &t->rq[e->a], t->rleft[e->a], at); break;
    case DE_REGOFF: for (int k = 0; k < 2; k++) if (t->pl[k].on) { t->pl[k].on = 2; if (t->pl[k].left > 2 * DW_B) t->pl[k].left = 2 * DW_B; } break;
    default: break;
    }
}
void dwi_track(dw *d, int i, dw_lane *y)
{
    dw_tstate *t = &d->t[i];
    const int  kind = d->s->tr[i].kind;
    int        e = 0, any = t->nev > 0 || t->pl[0].on || t->pl[1].on;
    uint8_t    mine[DW_VOICES];
    int        nm = 0;
    for (int k = 0; k < DW_VOICES; k++) if (d->v[k].on && d->v[k].tr == i) mine[nm++] = (uint8_t)k;
    any |= nm;
    if (!any && !t->tail) { t->peak *= .93f; t->gl = t->wl; t->gr = t->wr; t->cut = t->p[DP_CUT]; t->res = t->p[DP_RES]; t->mix = t->p[DP_MIX]; t->pw = (float)(t->p[DP_PW] - 64); return; }
    t->tail = any ? 24 : t->tail - 1; /* chunks for an effect to end in */
    memset(y->tl, 0, sizeof y->tl);
    memset(y->tr, 0, sizeof y->tr);
    for (int b = 0; b < DW_BLOCKS; b++) {
        const int from = b * DW_B;
        float    *l = y->tl + from, *r = y->tr + from;
        t->cut += ((float)t->p[DP_CUT] - t->cut) * .2f; t->res += ((float)t->p[DP_RES] - t->res) * .2f;
        t->mix += ((float)t->p[DP_MIX] - t->mix) * .2f; t->pw += ((float)(t->p[DP_PW] - 64) - t->pw) * .2f;
        for (; e < t->nev && t->ev[e].off < from + DW_B; e++) event(d, i, t, &t->ev[e], from);
        for (int k = 0; k < nm; k++) {
            dw_voice *v = &d->v[mine[k]];
            if (!v->on || v->tr != i) continue;
            int off = 0;
            if (v->on == 1) {
                if (v->wait >= DW_B) { v->wait -= DW_B; continue; }
                off = v->wait;
                v->wait = 0;
                v->on = 2;
                v->gain = 0;
            }
            if (v->gain == 0) {
                const float q = (float)v->vel * (1.0f / 127), s = (float)t->p[DP_VELA] * (1.0f / 127);
                v->gain = (1 - s + s * q * q) * (v->zn ? v->zn->gain : 1);
                v->rel = v->zn && v->zn->rel ? fall(d, (float)v->zn->rel) : 0;
                v->pan = v->zn ? v->zn->pan : 0;
            }
            if (kind == DK_VA && v->kind == DK_VA) dwi_va(d, t, v, y->x, DW_B - off);
            else if (v->kind == DK_PCM && v->zn) dwi_pcm(d, t, v, y->x, DW_B - off);
            else { v->on = 0; continue; }
            dwi_add(l + off, r + off, y->x, DW_B - off, v->pan > 0 ? 1 - v->pan : 1, v->pan < 0 ? 1 + v->pan : 1);
            if (v->on == 4 || (v->on == 3 && v->g < 1e-4f) || (v->on == 2 && v->ast && t->p[DP_AS] == 0 && v->g < 1e-4f)) v->on = 0;
            else if (v->flags & DV_SHORT) { v->flags &= (uint8_t)~DV_SHORT; v->on = 3; }
        }
        for (int k = 0; k < 2; k++) if (t->pl[k].on) played(d, t->st[k], &t->pl[k], l, r, DW_B);
        if (t->p[DP_FX]) { t->fpos = t->p[DP_FX] >= DF_CHOP ? (uint32_t)from : t->fpos; insert(d, t, l, r, DW_B, (float)t->p[DP_FXA] * (1.0f / 127), (float)t->p[DP_FXB] * (1.0f / 127)); }
    }
    const float q = (float)t->p[DP_DLY] * (1.0f / 127), s = (float)t->p[DP_REV] * (1.0f / 127);
    dwi_mix(y, t, q * q * .7f, s * s * .7f);
}

/* ---- all of it ------------------------------------------------------------------------------------- */

const float dwi_inv[DW_B + 1] = { 0, 1, 1/2.f, 1/3.f, 1/4.f, 1/5.f, 1/6.f, 1/7.f, 1/8.f, 1/9.f, 1/10.f, 1/11.f, 1/12.f, 1/13.f, 1/14.f, 1/15.f, 1/16.f, 1/17.f, 1/18.f, 1/19.f, 1/20.f, 1/21.f, 1/22.f,
    1/23.f, 1/24.f, 1/25.f, 1/26.f, 1/27.f, 1/28.f, 1/29.f, 1/30.f, 1/31.f, 1/32.f, 1/33.f, 1/34.f, 1/35.f, 1/36.f, 1/37.f, 1/38.f, 1/39.f, 1/40.f, 1/41.f, 1/42.f, 1/43.f, 1/44.f,
    1/45.f, 1/46.f, 1/47.f, 1/48.f, 1/49.f, 1/50.f, 1/51.f, 1/52.f, 1/53.f, 1/54.f, 1/55.f, 1/56.f, 1/57.f, 1/58.f, 1/59.f, 1/60.f, 1/61.f, 1/62.f, 1/63.f, 1/64.f };

static void lane_clear(dw_lane *y) { memset(y->l, 0, sizeof y->l); memset(y->r, 0, sizeof y->r); memset(y->d, 0, sizeof y->d); memset(y->s, 0, sizeof y->s); }
static void in_order(dw *d)
{
    const int n = d->s->ntr;
    for (int i = 0; i < n; i++) d->order[i] = (uint8_t)i;
    if (d->pair && d->now) for (int i = 1; i < n; i++) {
        const uint8_t q = d->order[i];
        int           k = i;
        while (k > 0 && d->cost[d->order[k - 1]] < d->cost[q]) { d->order[k] = d->order[k - 1]; k--; }
        d->order[k] = q;
    }
}
static uint32_t took(dw *d, int what, uint32_t from)
{
    if (!d->now) return 0;
    const uint32_t t = d->now();
    d->spent[what] += (uint32_t)((int32_t)(t - from - d->spent[what]) / 32);
    return t;
}
static void work(dw *d, dw_lane *y)
{
    for (;;) {
        const uint32_t k = d->pair ? __sync_fetch_and_add(&d->two[0], 1) : d->two[0]++;
        if ((k & 255) >= d->s->ntr) return;
        const int i = d->order[k & 255];
        const uint32_t t = d->now ? d->now() : 0;
        dwi_track(d, i, y);
        if (d->now) d->cost[i] += (uint32_t)((int32_t)(d->now() - t - d->cost[i]) / 4);
    }
}
void dw_help(dw *d)
{
    if (!d->pair || !__sync_bool_compare_and_swap(&d->two[1], 1, 2)) return; /* too late: it is all done */
    lane_clear(&d->lane[1]);
    work(d, &d->lane[1]);
    FENCE();
    d->two[1] = 3;
}
void dw_pair(dw *d, void (*wake)(void *), void *arg, void (*rest)(void), uint32_t *two) { d->two = two ? two : d->two_own; d->two[0] = d->two[1] = 0; d->wake = wake; d->wake_arg = arg; d->rest = rest; d->pair = wake != NULL; }

void dw_render(dw *d, int16_t *out)
{
    uint32_t t = d->now ? d->now() : 0;
    if (d->lock) d->lock(d->lock_arg, 1);
    d->tick0 = (uint32_t)(d->pos >> 32);
    dwi_seq(d);
    if (d->lock) d->lock(d->lock_arg, 0);
    t = took(d, 0, t);
    lane_clear(&d->lane[0]);
    in_order(d);
    d->two[0] = 0;
    if (d->pair) { d->two[1] = 1; FENCE(); d->wake(d->wake_arg); }
    work(d, &d->lane[0]);
    t = took(d, 1, t);
    if (d->pair && !__sync_bool_compare_and_swap(&d->two[1], 1, 0)) { /* it did come */
        for (int i = 0; d->two[1] != 3; i++) if (i > 2000 && d->rest) { d->rest(); i = 0; }
        FENCE();
        for (int i = 0; i < DW_CHUNK; i++) { d->lane[0].l[i] += d->lane[1].l[i]; d->lane[0].r[i] += d->lane[1].r[i]; d->lane[0].d[i] += d->lane[1].d[i]; d->lane[0].s[i] += d->lane[1].s[i]; }
        d->two[1] = 0;
    }
    t = took(d, 2, t);
    dwi_after(d, out);
    (void)took(d, 3, t);
    int n = 0;
    for (int i = 0; i < DW_VOICES; i++) n += d->v[i].on != 0;
    d->sounding = n;
    d->frame += DW_CHUNK;
}

/* ---- memory ------------------------------------------------------------------------------------------- */

static uint32_t echo_cap(uint32_t rate) { (void)rate; return DW_CHUNK > 128 ? 65536 : 8192; } /* frames, a power of two: 1.5 s */
size_t dw_slow_size(uint32_t rate) { return echo_cap(rate) * 2 * sizeof(int16_t) + DW_TRACKS * LINE * sizeof(int16_t); }
void dw_init(dw *d, dw_song *s, uint32_t rate, void *slow, void *room)
{
    memset(d, 0, sizeof *d);
    memset(slow, 0, dw_slow_size(rate));
    memset(room, 0, dw_room_size());
    d->s = s;
    d->two = d->two_own;
    d->rate = rate;
    d->per = rate == 44100 ? 1 / 44100.f : rate == 22050 ? 1 / 22050.f : rate == 48000 ? 1 / 48000.f : dw_rcp((float)rate);
    d->next = -1; d->marked = DW_NONE;
    d->limit = DW_VOICES - DW_SPARE;
    d->dl = slow;
    d->dcap = echo_cap(rate);
    d->rl = room;
    d->lg = 1; d->lneed = 1; d->gr = 1; d->rmix = 1;
    for (int t = 0; t < DW_TRACKS; t++) { d->t[t].line = d->dl + d->dcap * 2 + t * LINE; d->t[t].mono = -1; memset(d->t[t].ovp, DW_NONE, DW_LANES); d->t[t].clip = DW_NONE; }
}
void dw_forget(dw *d)
{
    d->playing = 0; d->count = 0; d->next = -1; d->rep = 0; d->pos = 0; d->scene = 0; d->tick = 0;
    memset(d->v, 0, sizeof d->v);
    memset(d->down, 0, sizeof d->down);
    for (int t = 0; t < DW_TRACKS; t++) {
        dw_tstate *x = &d->t[t];
        const dw_inst *in = x->inst; int16_t *line = x->line; dw_stream *st[2] = { x->st[0], x->st[1] };
        memset(x, 0, sizeof *x);
        x->inst = in; x->line = line; x->st[0] = st[0]; x->st[1] = st[1]; x->mono = -1; x->clip = DW_NONE;
        memset(x->ovp, DW_NONE, DW_LANES);
    }
}

/* ---- the disk's side of a stream ---------------------------------------------------------------------------- */

int dw_stream_wants(dw_stream *s, uint32_t *file, uint32_t *from, uint32_t *n, int16_t **to)
{
    const uint32_t g = s->gen;
    if (!g) return 0;
    FENCE();
    if (s->have != g) {
        s->file_ = s->file;
        s->filled = s->from;
        FENCE();
        if (s->gen != g) return 0; /* another asked meanwhile: next time */
        s->have = g;
    }
    const uint32_t read = s->read_to;
    /* Too late for what was next: from where it is now, and at once.  Asked again
     * later it would be too late again, and so to the end of the piece. */
    if (s->filled + 64 < read) s->filled = read;
    const uint32_t at = s->filled;
    const uint32_t kept = at > read ? at - read : 0, room = s->cap - 256 > kept ? s->cap - 256 - kept : 0, edge = s->cap - (at & (s->cap - 1));
    if (room < s->cap / 16) return 0;
    *file = s->file_; *from = at; *to = s->ring + (at & (s->cap - 1)) * 2;
    *n = room < edge ? room : edge;
    if (*n > 4096) *n = 4096;
    s->asked = g;
    return 1;
}
void dw_stream_got(dw_stream *s, uint32_t n)
{
    FENCE();
    if (s->asked == s->have) s->filled += n;
}
