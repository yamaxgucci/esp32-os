/* MUSICGEN - see mg_live.h.  Here is what runs once a sound; mg_live_run.c runs every block.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg_live_i.h"

static double hz_of(double e) { return (mg_exp(e * 2.302585092994046) - 1) / .00437; }

size_t mg_live_size(size_t *fast) { *fast = sizeof(core); return sizeof(mg_live); }
int    mg_live_count(const mg_live *l, int *readers)
{
    if (readers) { *readers = 0; for (int i = 0; i < MGL_READERS; i++) *readers += l->r[i].on; }
    return l->nt;
}

static void tier_init(ltier *t, int k)
{
    static const double lo[2] = { 30, 620 }, hi[2] = { 620, 11025 };
    static const double el[2] = { .05350100238641512, .569303667630597 }, eh[2] = { .569303667630597, 1.6917819013171942 }; /* log10(1 + .00437 f) */
    const int N = k ? 256 : 1024, nb = t->nb;
    for (int i = 0; i < nb; i++) { t->fc[i] = (float)((hz_of(el[k] + (eh[k] - el[k]) * i / nb) + hz_of(el[k] + (eh[k] - el[k]) * (i + 1) / nb)) / 2); t->cnt[i] = 0; float q = t->fc[i] * (1.0f / SR); q *= q; t->dl[i] = dull_l(q); t->dr[i] = dull_r(q); }
    t->n = N; t->hop = N / 4; t->gain = 2.0f * (N / 4) / N / N;
    t->lo = N; t->hi = 0;
    for (int i = 1; i < 128; i++) {
        const float f = (float)i * SR / N;
        if (f < (float)lo[k] || (!k && f >= (float)hi[k])) continue;
        int j = 0;
        while (j < nb && t->fc[j] < f) j++;
        t->ia[i] = (int8_t)(j ? j - 1 : 0); t->ib[i] = (int8_t)(j == nb ? nb - 1 : j);
        t->w[i] = j && j < nb ? (f - t->fc[j - 1]) / (t->fc[j] - t->fc[j - 1]) : 0;
        t->cnt[t->ia[i]] += 1 - t->w[i]; t->cnt[t->ib[i]] += t->w[i];
        if (i < t->lo) t->lo = i;
        t->hi = i;
    }
}

void mg_live_reset(mg_live *l)
{
    for (int i = 0; i < MGL_READERS; i++) l->r[i].on = 0;
    for (int i = 0; i < MGL_TONES; i++) l->tone[i].next = (int16_t)(i + 1 < MGL_TONES ? i + 1 : -1);
    for (int i = 0; i < TAIL; i++) { l->o[0][i] = 0; l->o[OUTS - 1][i] = 0; }
    l->free = 0; l->nt = 0; l->now = 0; l->t[0].next = l->t[1].next = 0; l->rv = l->dl = 0;
}
void mg_live_init(mg_live *l, void *fast)
{
    uint8_t *b = (uint8_t *)l;
    core    *q = fast;
    for (size_t i = 0; i < sizeof *l; i++) b[i] = 0;
    l->sn = q->sn; l->db = q->db; l->re = q->re; l->im = q->im; l->o = q->o; l->tone = q->tone;
    l->db[0] = 0;
    for (int i = 0; i <= NSIN; i++) l->sn[i] = (float)mg_sin(MG_PI * 2 * i / NSIN);
    for (int i = 1; i < 257; i++) l->db[i] = mgf_exp2(((i > 255 ? 255 : i) - 255) * .0664386f);
    l->rnd = 77;
    mg_live_reset(l);
}

int mg_live_open(mg_live *l, const uint8_t *z, const uint8_t *p, int from, int to, int fade, float rate, float weight)
{
    int i = 0, n = 0;
    while (i < MGL_READERS && l->r[i].on) i++;
    if (i == MGL_READERS) return -1;
    reader *r = &l->r[i];
    band   *b = r->b;
    r->tone = z + 4; r->left = r16(z + 2); r->from = (float)from; r->rate = rate; r->len = (int)((float)(to - from) * mgf_rcp(rate)); r->st = l->now + MGL_AHEAD;
    r->w0 = r->w1 = fade ? 0 : 1; r->dw = fade ? (float)B / (float)fade : 0;
    r->mv = 1; for (int k = 0; k < NB; k++) r->pl[k] = r->pr[k] = 0;
    r->gl[0] = r->gl[1] = r->gr[0] = r->gr[1] = r->rev = r->dly = r->ifc = r->lev[0] = r->lev[1] = 0; r->head = -1; r->weight = weight;
    for (int k = 0; k < 2; k++) {
        ltier    *t = &l->t[k];
        const int nb = *p++;
        if ((t->nb && nb != t->nb) || (n += nb) > NB) return -1; /* the whole bank is squeezed alike */
        if (!t->nb) { t->nb = nb; tier_init(t, k); }
        for (int j = 0; j < nb; j++, b++) {
            const int m = r16(p);
            p += 2;
            b->co = *p++; b->t0 = b->t1 = p[0]; SIDES(b->l1, b->r1, p[1], p[2]); b->l0 = b->l1; b->r0 = b->r1; b->left = (uint16_t)(m - 1); b->p = p + 3;
            p += 3 * m;
        }
    }
    r->on = 1; r->sharp = !fade && !from;
    return i;
}
void mg_live_fade(mg_live *l, int i, int len) { if (i >= 0) l->r[i].dw = -(float)B / (float)(len < B ? B : len); }
int  mg_live_left(const mg_live *l, int i) { return l->r[i].len - (l->now + MGL_AHEAD - l->r[i].st); }
void mg_live_close(mg_live *l, int i)
{
    if (i < 0 || !l->r[i].on) return;
    reader *r = &l->r[i];
    r->on = 0;
    while (r->head >= 0) { const int16_t q = r->head; r->head = l->tone[q].next; l->tone[q].next = l->free; l->free = q; l->nt--; }
}

void mg_live_gains(mg_live *l, int i, const float g[2], float left, float right, float rev, float dly, float fc, float move, float weight)
{
    reader *r = &l->r[i];
    for (int k = 0; k < 2; k++) { r->gl[k] = g[k] * left; r->gr[k] = g[k] * right; }
    r->mv = move; r->rev = rev; r->dly = dly; r->weight = weight; r->ifc = fc > 0 ? mgf_rcp(fc) : 0;
}
float mg_live_level(const mg_live *l, int i) { const reader *r = &l->r[i]; return mgf_sqrt(r->lev[0] + r->lev[1]) * bend(r->w1); }
