/*
 * MUSICGEN - what keeps a loop from being a loop.
 *
 * Thinning: a busy part does not switch on or off, it goes from sixteenths to
 * eighths to quarters to nothing.  Variation: no figure is heard more than
 * four bars running; a rare hit is counted hit by hit, three in place and the
 * fourth somewhere else.  Neither knows which style it is working on.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "mg.h"

void mg_try_bar(mg_comp *c, double e);

/* ---- voices ------------------------------------------------------------- */

#define VK_THEME 0xffffu
enum { P_KICK = 1, P_SNARE, P_HAT, P_RIDE }; /* else 128 + key; 0 = melodic */
#define VK(tr, part) (uint16_t)(((tr) << 8) | (part))
#define PART(k) ((k) == VK_THEME ? 0 : (k) & 255)

static int slot(double g) { return (int)mg_round(g * 8); }

static int part_of(int p)
{
    switch (p) {
    case 35: case 36: return P_KICK;
    case 37: case 38: case 39: case 40: return P_SNARE;
    case 42: case 44: case 46: return P_HAT;
    case 51: case 53: return P_RIDE;
    default: return 128 + (p & 127);
    }
}
uint16_t mg_vkey(const mg_comp *c, const mg_ev *e)
{
    if (c->tr[e->tr].drum) return VK(e->tr, part_of(e->p));
    return e->fl & MG_TH ? VK_THEME : VK(e->tr, 0);
}
/* the voice's name goes on hash h: that is what its randomness hangs on */
static uint32_t hash_key(const mg_comp *c, uint32_t h, uint16_t k)
{
    static const char *const pn[] = { "", ":kick", ":snare", ":hat", ":ride" };
    if (k == VK_THEME) return mg_hash_s(h, "theme");
    h = mg_hash_s(h, c->tr[k >> 8].id);
    const int p = k & 255;
    return p < 128 ? mg_hash_s(h, pn[p]) : mg_hash_i(mg_hash_s(h, ":p"), p - 128);
}

static int vfind(const mg_voices *v, uint16_t k)
{
    for (int i = 0; i < v->n; i++) if (!v->v[i].dead && v->v[i].key == k) return i;
    return -1;
}
void mg_voices_of(const mg_comp *c, const mg_list *l, mg_voices *v)
{
    MG_BREATH();
    v->n = 0;
    for (int i = 0; i < l->n; i++) {
        const mg_ev *e = &l->pool[l->ix[i]];
        if (e->type != MG_NOTE) continue;
        if (c->tr[e->tr].drum && (e->p == 49 || e->p == 57 || e->p == 55 || e->p == 52)) continue; /* crashes */
        const uint16_t k = mg_vkey(c, e);
        int j = vfind(v, k);
        if (j < 0) {
            if (v->n >= MG_MAXVO) continue;
            j = v->n++;
            v->v[j].key = k; v->v[j].n = 0; v->v[j].dead = 0;
        }
        if (v->v[j].n < MG_VOEV) v->v[j].id[v->v[j].n++] = l->ix[i];
    }
}

/* notes that sound together, in time order */
typedef struct { int s, n; uint16_t id[14]; double g; } grp;
typedef struct { int n; grp g[MG_VOEV]; } grps;
/* one place at a time needs these, and they are too big for a small stack */
static grps s_g;

static void group(const mg_list *l, const uint16_t *id, int n, grps *G)
{
    G->n = 0;
    for (int i = 0; i < n; i++) {
        const int s = slot(l->pool[id[i]].g);
        int j = 0;
        while (j < G->n && G->g[j].s < s) j++;
        if (j == G->n || G->g[j].s != s) {
            for (int k = G->n; k > j; k--) G->g[k] = G->g[k - 1];
            G->n++;
            G->g[j].s = s; G->g[j].g = s / 8.0; G->g[j].n = 0;
        }
        if (G->g[j].n < 14) G->g[j].id[G->g[j].n++] = id[i];
    }
}

/* the figure: where the sounds are; the accents of a busy one; a theme's notes */
static uint32_t sig(const mg_list *l, uint16_t key, const uint16_t *id, int n)
{
    struct { int s, p; double a; } G[MG_VOEV];
    int    cnt = 0;
    double m = 0;
    if (!n) return 0;
    for (int i = 0; i < n; i++) {
        const mg_ev *x = &l->pool[id[i]];
        const int s = slot(x->g);
        int j = 0;
        while (j < cnt && G[j].s < s) j++;
        if (j == cnt || G[j].s != s) {
            for (int k = cnt; k > j; k--) G[k] = G[k - 1];
            cnt++;
            G[j].s = s; G[j].p = -1; G[j].a = 0;
        }
        G[j].a = mg_max(G[j].a, x->a);
        if (x->p > G[j].p) G[j].p = x->p;
        m = mg_max(m, x->a);
    }
    uint32_t h = MG_HASH0;
    for (int i = 0; i < cnt; i++) {
        h = (h ^ (uint32_t)(G[i].s + 1)) * 16777619u;
        h = (h ^ (uint32_t)(key == VK_THEME ? 2 + G[i].p % 12 : cnt > 8 && G[i].a > m * .8 ? 1 : 0)) * 16777619u;
    }
    return h ? h : 1;
}

/* ---- thinning ----------------------------------------------------------- */

static int level(int s) { return s % 32 == 0 ? 4 : s % 16 == 0 ? 3 : s % 8 == 0 ? 2 : s % 4 == 0 ? 1 : 0; }

/* half as many: weak beats go first; if all weigh the same, every other one */
static int halve(int *g, int n)
{
    int m;
    for (int l = 1; l <= 3; l++) {
        m = 0;
        for (int i = 0; i < n; i++) m += level(g[i]) >= l;
        if (m >= n * .3 && m <= n * .7) {
            int k = 0;
            for (int i = 0; i < n; i++) if (level(g[i]) >= l) g[k++] = g[i];
            return k;
        }
    }
    m = 0;
    for (int i = 0; i < n; i += 2) g[m++] = g[i];
    return m;
}
static int spots(const mg_list *l, const uint16_t *id, int n, int *out)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        const int s = slot(l->pool[id[i]].g);
        int j = 0;
        while (j < m && out[j] < s) j++;
        if (j < m && out[j] == s) continue;
        for (int k = m; k > j; k--) out[k] = out[k - 1];
        out[j] = s; m++;
    }
    return m;
}
static int find(const int *a, int n, int v)
{
    for (int i = 0; i < n; i++) if (a[i] == v) return i;
    return -1;
}
static int has16(const uint16_t *a, int n, uint16_t v)
{
    for (int i = 0; i < n; i++) if (a[i] == v) return 1;
    return 0;
}

void mg_thin(mg_comp *c, double e, int drop, double jump)
{
    static const struct { double d; int times; } step[4] = { { .08, 1 }, { -.08, 1 }, { .16, 2 }, { -.16, 2 } };
    uint16_t on[24];
    int      non = 0, full[MG_VOEV], cur[MG_VOEV], keep[MG_VOEV];
    if (drop) { c->nthinned = 0; return; }
    mg_list   *ev = &c->ev, *alt = &c->alt;
    mg_voices *now = &c->va, *V = &c->vb;
    mg_voices_of(c, ev, now);
#define MARK(k) do { if (!has16(on, non, k) && non < 24) on[non++] = (k); } while (0)
    for (int q = 0; q < 4; q++) {
        const double d = step[q].d, x = e + d;
        const int    times = step[q].times;
        if (x <= 0 || x >= 1 || (d > 0 && jump >= .15 && x <= e + jump)) continue;
        mg_try_bar(c, x);
        mg_voices_of(c, alt, V);
        for (int i = 0; i < V->n; i++) {
            const uint16_t k = V->v[i].key, *a = V->v[i].id;
            const int      na = V->v[i].n;
            if (k == VK_THEME || has16(on, non, k) || (c->lastbar && !has16(c->thinned, c->nthinned, k))) continue;
            const int w = vfind(now, k), nf = spots(alt, a, na, full);
            const int nc = w < 0 ? 0 : spots(ev, now->v[w].id, now->v[w].n, cur);
            if (nf < 5 || nc * 2 > nf) continue;
            int nk = nf;
            for (int j = 0; j < nf; j++) keep[j] = full[j];
            for (int j = 0; j < times; j++) nk = halve(keep, nk);
            if (nk <= nc * 1.3) continue;
            const int tr = alt->pool[a[0]].tr;
            MARK(k);
            if (w >= 0) for (int j = 0; j < now->v[w].n; j++) mg_list_del(ev, now->v[w].id[j]);
            for (int j = 0; j < na; j++) {
                mg_ev     y = alt->pool[a[j]];
                const int g = slot(y.g), at = find(keep, nk, g);
                if (at < 0) continue;
                const double next = at + 1 < nk ? keep[at + 1] / 8.0 : MG_BPB, gg = g / 8.0;
                const int    pi = find(full, nf, g) - 1;
                y.v = (int16_t)mg_max(4, mg_round(y.v * (times > 1 ? .78 : .9)));
                if (!c->tr[tr].drum) y.d = mg_min(mg_max(y.d, mg_min(y.d * 1.7, .4)), mg_max(y.d, next - gg));
                if ((y.fl & MG_SLIDE) && !(pi >= 0 && find(keep, nk, full[pi]) >= 0)) y.fl &= (uint8_t)~MG_SLIDE;
                (void)mg_list_add(ev, &y);
            }
            int any = 0;
            for (int j = 0; j < ev->n; j++) { const mg_ev *y = &ev->pool[ev->ix[j]]; any |= y->type != MG_NOTE && y->tr == tr; }
            if (!any) for (int j = 0; j < alt->n; j++) {
                const mg_ev *y = &alt->pool[alt->ix[j]];
                if (y->type != MG_NOTE && y->tr == tr) (void)mg_list_add(ev, y);
            }
        }
    }
    /* near the bottom of the scale even the constant parts play half as often */
    if (e < .24) {
        mg_voices_of(c, ev, V);
        for (int i = 0; i < V->n; i++) {
            const uint16_t k = V->v[i].key;
            const int      n = spots(ev, V->v[i].id, V->v[i].n, full);
            if (k == VK_THEME || n <= 10 || (c->lastbar && !has16(c->thinned, c->nthinned, k))) continue;
            for (int j = 0; j < n; j++) keep[j] = full[j];
            const int nk = halve(keep, n);
            MARK(k);
            for (int j = 0; j < V->v[i].n; j++) {
                mg_ev    *y = &ev->pool[V->v[i].id[j]];
                const int s = slot(y->g), pi = find(full, n, s) - 1;
                if (find(keep, nk, s) < 0) mg_list_del(ev, V->v[i].id[j]);
                else if ((y->fl & MG_SLIDE) && !(pi >= 0 && find(keep, nk, full[pi]) >= 0)) y->fl &= (uint8_t)~MG_SLIDE;
            }
        }
    }
    c->nthinned = non;
    for (int i = 0; i < non; i++) c->thinned[i] = on[i];
}

/* ---- variation ---------------------------------------------------------- */

static const double k_span[3] = { 1.5, 1.5, 6 }, k_free[4] = { 1.2, 3, 4.4, 1.4 };

static mg_vst *state(mg_comp *c, uint16_t k)
{
    mg_vst *s = c->vst;
    for (int i = 0; i < 40; i++, s++) {
        if (s->used && s->key == k) return s;
        if (!s->used) { s->used = 1; s->key = k; s->cklim = -1; return s; }
    }
    return &c->vst[39];
}
static mg_comp *s_c; /* whose bar is being varied */

static int seen(uint32_t q)
{
    for (int i = 0; i < 64 && i < s_c->nseen; i++) if (s_c->seen[i] == q) return 1;
    return 0;
}
static void note(mg_vst *s, uint32_t q, uint32_t base)
{
    s->run = s->hn && q == s->h[0] ? (int16_t)(s->run + 1) : 1;
    if (s->hn < 18) s->hn++;
    for (int i = s->hn - 1; i > 0; i--) s->h[i] = s->h[i - 1];
    s->h[0] = q;
    if (q && s->key == VK_THEME) {
        const uint32_t b = base ? base : q;
        if (!seen(b)) s_c->seen[s_c->nseen++ & 63] = b;
    }
}

/* one change of one figure */
typedef struct {
    mg_comp  *c;
    mg_list  *ev;
    uint16_t *a; int na;
    uint16_t  key;
    int       drum, th, kind;
    mg_rng   *R;
    grps     *G;
    int8_t    inner[MG_VOEV], weak[MG_VOEV]; int ni, nw;
    uint64_t  used;
    double    st, top;
} chg;

#define USED(x, s) ((s) >= 0 && (s) < 64 && ((x)->used >> (s) & 1))
#define EV(x, id) (&(x)->ev->pool[id])

static int some(chg *x, const int8_t *l, int n) { return n ? l[mg_idx(x->R, n)] : -1; }
static double somed(chg *x, const double *l, int n) { return n ? l[mg_idx(x->R, n)] : -1; }
static void retime(chg *x, mg_ev *y, double g)
{
    y->t = mg_max(0, y->t + mg_swing(x->c, g) - mg_swing(x->c, y->g));
    y->g = g;
}
static void loud(mg_ev *y, double m)
{
    y->v = (int16_t)mg_max(5, mg_min(127, mg_round(y->v * m)));
    y->a = mg_min(1, y->a * m);
}
static mg_ev *copy(chg *x, const mg_ev *src, double g, double m, double d)
{
    static mg_ev lost;
    mg_ev y = *src;
    y.d = d >= 0 ? d : mg_min(src->d, MG_BPB - g);
    y.fl &= (uint8_t)~MG_SLIDE;
    retime(x, &y, g);
    loud(&y, m);
    if (x->c->nch > 1 && !x->drum && !x->th) { /* another chord by then */
        const mg_chord *ch = mg_chord_at(x->c, mg_min(g, MG_BPB - .01));
        if (ch != mg_chord_at(x->c, src->g)) {
            int8_t p[8];
            int    n = 0;
            for (; n < ch->n && n < 8; n++) p[n] = (int8_t)mg_mod(ch->pcs[n] + x->c->key, 12);
            y.p = (int16_t)mg_nearest(y.p, p, n, 0);
        }
    }
    const int id = mg_list_add(x->ev, &y);
    if (id < 0) { lost = y; return &lost; }
    if (x->na < MG_VOEV) x->a[x->na++] = (uint16_t)id;
    return EV(x, id);
}
static void kill(chg *x, const grp *g)
{
    for (int i = 0; i < g->n; i++) {
        mg_list_del(x->ev, g->id[i]);
        int j = 0;
        while (j < x->na && x->a[j] != g->id[i]) j++;
        if (j < x->na) for (x->na--; j < x->na; j++) x->a[j] = x->a[j + 1];
    }
}
static double room(chg *x, double g, double d) /* a long sound makes way for a new one */
{
    for (int i = 0; i < x->G->n; i++) {
        const grp *o = &x->G->g[i];
        if (o->g < g) for (int k = 0; k < o->n; k++) {
            mg_ev *y = EV(x, o->id[k]);
            if (!x->drum && y->d > g - o->g && y->d < MG_BPB) y->d = mg_max(.1, g - o->g - .02);
        }
    }
    return mg_min(d, MG_BPB - g);
}
static int step(chg *x, int p, int dir, double g)
{
    const mg_scale sc = x->c->nch > 1 ? mg_scale_for(x->c->mode, mg_chord_at(x->c, mg_min(g, MG_BPB - .01))) : x->c->sc;
    for (int i = 1; i < 5; i++)
        for (int k = 0; k < 7; k++)
            if (mg_mod(sc.d[k] + x->c->key, 12) == mg_mod(p + dir * i, 12)) return p + dir * i;
    return p;
}

enum { O_NONE, O_LATE, O_DROP, O_ADD, O_GHOST, O_TWICE, O_SPLIT, O_ACCENT, O_OPEN, O_SWAP,
       O_OCT, O_GAP, O_ROLL, O_TURN, O_PASS, O_REST };

static void do_op(chg *x, int op)
{
    grps *G = x->G;
    int   i, k, n;
    switch (op) {
    case O_LATE: {
        int8_t l[MG_VOEV + 1];
        n = 0;
        if (x->kind == P_SNARE && x->ni) l[n++] = x->inner[x->ni - 1];
        for (i = 0; i < x->ni; i++) l[n++] = x->inner[i];
        if ((i = some(x, l, n)) < 0) return;
        const grp *q = &G->g[i];
        const double o[4] = { -2 * x->st, -x->st, x->st, 2 * x->st };
        double w[4];
        int m = 0;
        for (k = 0; k < 4; k++) { const double t = q->g + o[k]; if (t > .1 && t < MG_BPB - .1 && !USED(x, slot(t))) w[m++] = t; }
        const double g = somed(x, w, m);
        if (m) for (k = 0; k < q->n; k++) {
            mg_ev *y = EV(x, q->id[k]);
            if (g > y->g) y->d = mg_max(.1, mg_min(y->d, MG_BPB - g));
            retime(x, y, g);
        }
        return; }
    case O_DROP:
        i = x->nw && G->n > 4 ? some(x, x->weak, x->nw) : some(x, x->inner, x->ni);
        if (i >= 0 && G->n > 1) kill(x, &G->g[i]);
        return;
    case O_ADD: {
        double w[32];
        n = 0;
        for (double t = x->st; t < MG_BPB - .01; t += x->st) if (!USED(x, slot(t)) && n < 32) w[n++] = t;
        if (!n) return;
        const double g = somed(x, w, n);
        const grp *src = &G->g[0];
        for (i = 0; i < G->n; i++) if (G->g[i].g < g) src = &G->g[i];
        const double d = room(x, g, EV(x, src->id[0])->d);
        for (k = 0; k < src->n; k++) { const double m = mg_r(x->R, .5, .8); copy(x, EV(x, src->id[k]), g, m, d); }
        return; }
    case O_GHOST: case O_TWICE: {
        static const double og[3] = { -.25, .25, -.5 }, ot[3] = { .5, .75, .25 };
        const int gh = op == O_GHOST;
        if (gh) i = some(x, x->inner, x->ni);
        else i = x->ni > 2 ? some(x, x->inner + x->ni - 2, 2) : some(x, x->inner, x->ni);
        if (i < 0) return;
        const grp *q = &G->g[i];
        for (k = 0; k < 3; k++) {
            const double t = q->g + (gh ? og[k] : ot[k]);
            if ((!gh || t > .1) && t < MG_BPB - .1 && !USED(x, slot(t))) {
                for (n = 0; n < q->n; n++) { const mg_ev *y = EV(x, q->id[n]); copy(x, y, t, gh ? .42 : .85, gh ? mg_min(y->d, .25) : -1); }
                break;
            }
        }
        return; }
    case O_SPLIT: {
        int8_t l[MG_VOEV];
        for (n = i = 0; i < G->n; i++) if (G->g[i].g + .5 < MG_BPB && !USED(x, slot(G->g[i].g + .5))) l[n++] = (int8_t)i;
        if ((i = some(x, l, n)) < 0) return;
        const grp *q = &G->g[i];
        const double g = q->g + .5, d = room(x, g, EV(x, q->id[0])->d);
        for (k = 0; k < q->n; k++) copy(x, EV(x, q->id[k]), g, .75, d);
        return; }
    case O_ACCENT: {
        int8_t hi[MG_VOEV], lo[MG_VOEV];
        int nh = 0, nl = 0;
        for (i = 0; i < x->ni; i++) {
            const grp *q = &G->g[x->inner[i]];
            int s = 0;
            for (k = 0; k < q->n; k++) s |= EV(x, q->id[k])->a > x->top * .8;
            if (s) hi[nh++] = x->inner[i]; else lo[nl++] = x->inner[i];
        }
        const int u = some(x, lo, nl), w = some(x, hi, nh);
        if (u >= 0) for (k = 0; k < G->g[u].n; k++) { mg_ev *y = EV(x, G->g[u].id[k]); loud(y, mg_min(1.7, x->top / mg_max(.05, y->a))); }
        if (w >= 0) for (k = 0; k < G->g[w].n; k++) loud(EV(x, G->g[w].id[k]), .6);
        return; }
    case O_OPEN: {
        const int u = some(x, x->weak, x->nw);
        if (u >= 0) for (k = 0; k < G->g[u].n; k++) { mg_ev *y = EV(x, G->g[u].id[k]); if (y->p == 42) y->p = 46; }
        const int z = some(x, x->inner, x->ni);
        if (z >= 0 && z != u) kill(x, &G->g[z]);
        return; }
    case O_SWAP: {
        if (x->ni < 3) return;
        i = mg_i(x->R, 0, x->ni - 2);
        mg_ev *p = EV(x, G->g[x->inner[i]].id[0]), *q = EV(x, G->g[x->inner[i + 1]].id[0]);
        if (p->p != q->p) { const int16_t t = p->p; p->p = q->p; q->p = t; } else do_op(x, O_OCT);
        do_op(x, O_DROP);
        return; }
    case O_OCT:
        i = x->nw ? some(x, x->weak, x->nw) : some(x, x->inner, x->ni);
        if (i < 0) return;
        for (k = 0; k < G->g[i].n; k++) {
            mg_ev *y = EV(x, G->g[i].id[k]);
            const mg_track *T = &x->c->tr[y->tr];
            y->p = (int16_t)(y->p + (y->p + 12 <= T->hi ? 12 : y->p - 12 >= T->lo ? -12 : 0));
        }
        do_op(x, O_ACCENT);
        return;
    case O_GAP: {
        if (G->n < 7) { do_op(x, O_DROP); return; }
        n = mg_i(x->R, 2, 3);
        i = mg_i(x->R, 1, G->n - n);
        if (mg_ch(x->R, .6)) { for (k = i; k < i + n && k < G->n; k++) kill(x, &G->g[k]); return; }
        int8_t l[MG_VOEV];
        for (k = 0; k < x->ni; k++) l[k] = x->inner[k];
        mg_shuf(x->R, l, x->ni);
        for (k = 0; k < n && k < x->ni; k++) kill(x, &G->g[l[k]]);
        return; }
    case O_ROLL: {
        static const double w[3] = { 2, 2, .8 };
        static const int8_t len[3] = { 1, 2, 4 };
        int8_t l[MG_VOEV];
        for (n = i = 0; i < G->n; i++) {
            const grp *q = &G->g[i];
            if (q->s % 2 == 0 && q->g + .2 < MG_BPB && !USED(x, q->s + 1)) l[n++] = (int8_t)i;
        }
        if (G->n < 6 || !n) { do_op(x, O_DROP); return; }
        i = mg_i(x->R, 0, n - 1);
        const int to = i + len[mg_w(x->R, w, 3)];
        for (; i < to && i < n; i++) {
            const grp *q = &G->g[l[i]];
            for (k = 0; k < q->n; k++) {
                mg_ev *y = EV(x, q->id[k]);
                y->d = mg_min(y->d, .11);
                const double m = mg_r(x->R, .6, .85);
                copy(x, y, q->g + .125, m, .11);
            }
        }
        if (mg_ch(x->R, .35) && (i = some(x, x->inner, x->ni)) >= 0) kill(x, &G->g[i]);
        return; }
    case O_TURN: {
        i = x->nw ? some(x, x->weak, x->nw) : some(x, x->inner, x->ni);
        if (i < 0) return;
        const int dir = mg_idx(x->R, 2) ? 1 : -1;
        for (k = 0; k < G->g[i].n; k++) { mg_ev *y = EV(x, G->g[i].id[k]); y->p = (int16_t)step(x, y->p, dir, y->g); }
        return; }
    case O_PASS: {
        int8_t l[MG_VOEV];
        for (n = i = 0; i < G->n; i++) { const double d = EV(x, G->g[i].id[0])->d; if (d > .45 && G->g[i].g + d / 2 < MG_BPB) l[n++] = (int8_t)i; }
        if ((i = some(x, l, n)) < 0) return;
        const grp *q = &G->g[i];
        const mg_ev *f = EV(x, q->id[0]);
        const int dir = i + 1 < G->n && EV(x, G->g[i + 1].id[0])->p < f->p ? -1 : 1;
        const double h = mg_max(.25, mg_round(f->d * 2) / 4), g = q->g + h;
        if (USED(x, slot(g)) || g > MG_BPB - .2) return;
        for (k = 0; k < q->n; k++) {
            mg_ev *y = EV(x, q->id[k]);
            const double d = y->d - h;
            if (d < .1) continue;
            y->d = h * .95;
            const int p = y->p;
            copy(x, y, g, .85, d)->p = (int16_t)step(x, p, dir, g);
        }
        return; }
    case O_REST: {
        i = some(x, x->weak, x->nw);
        if (i < 0 || G->n < 3) return;
        const double d = mg_min(1, EV(x, G->g[i].id[0])->d);
        if (i > 0) for (k = 0; k < G->g[i - 1].n; k++) EV(x, G->g[i - 1].id[k])->d += d;
        kill(x, &G->g[i]);
        return; }
    default: return;
    }
}

static const int8_t k_snare[] = { O_LATE, O_LATE, O_GHOST, O_TWICE, O_ADD, O_DROP, 0 };
static const int8_t k_kick[] = { O_ADD, O_ADD, O_TWICE, O_DROP, O_LATE, 0 };
static const int8_t k_hatm[] = { O_GAP, O_GAP, O_ROLL, O_ROLL, O_OPEN, O_ACCENT, O_LATE, 0 };
static const int8_t k_hat[] = { O_OPEN, O_DROP, O_ROLL, O_ACCENT, O_ADD, O_LATE, 0 };
static const int8_t k_drm[] = { O_GAP, O_GAP, O_ROLL, O_ACCENT, O_LATE, 0 };
static const int8_t k_dr[] = { O_LATE, O_ADD, O_DROP, O_TWICE, O_GHOST, 0 };
static const int8_t k_thb[] = { O_TURN, O_PASS, O_REST, 0 };
static const int8_t k_th[] = { O_TURN, O_PASS, O_PASS, O_REST, O_LATE, 0 };
static const int8_t k_sl[] = { O_DROP, O_GAP, O_ACCENT, O_OCT, O_SWAP, 0 };
static const int8_t k_bent[] = { O_DROP, O_ADD, 0 };
static const int8_t k_many[] = { O_GAP, O_GAP, O_ROLL, O_SWAP, O_OCT, O_LATE, O_ACCENT, 0 };
static const int8_t k_few[] = { O_LATE, O_DROP, O_ADD, O_SPLIT, O_SWAP, O_OCT, O_ACCENT, 0 };
static const int8_t k_last[] = { O_ADD, O_DROP, O_SPLIT, O_GHOST, O_ADD, O_DROP, O_ACCENT, O_ADD, O_DROP, O_DROP, O_ADD };

/* what a failed try has to be undone from; static for the same reason as s_g */
static struct { uint16_t ix[MG_MAXEV], a[MG_VOEV]; mg_ev keep[MG_VOEV]; } s_undo;

static uint32_t change(mg_comp *c, uint16_t key, const uint16_t *ids, int nids, uint32_t q, mg_vst *s, mg_rng *R)
{
    chg      x;
    uint16_t a[MG_VOEV];
    int      i, slid = 0, bent = 0, fast = 0;
    uint32_t trs = 0;
    x.c = c; x.ev = &c->ev; x.R = R; x.key = key; x.G = &s_g; x.a = a; x.na = nids;
    x.th = key == VK_THEME; x.kind = PART(key); x.drum = x.kind != 0;
    x.top = 0;
    for (i = 0; i < nids; i++) {
        const mg_ev *y = EV(&x, ids[i]);
        a[i] = ids[i];
        slid |= y->fl & MG_SLIDE; trs |= 1u << y->tr; x.top = mg_max(x.top, y->a);
    }
    for (i = 0; i < c->ev.n; i++) { const mg_ev *y = mg_at(c, i); bent |= y->type == MG_PB && y->a != 0 && (trs >> y->tr & 1); }
    group(x.ev, a, nids, x.G);
    x.ni = x.nw = 0;
    uint64_t used0 = 0;
    for (i = 0; i < x.G->n; i++) {
        const int sl = x.G->g[i].s;
        if (sl < 64) used0 |= 1ull << sl;
        fast |= sl % 4;
        if (sl > 0) { x.inner[x.ni++] = (int8_t)i; if (sl % 8) x.weak[x.nw++] = (int8_t)i; }
    }
    x.used = used0;
    x.st = fast || x.drum ? .25 : .5;
    const int     many = x.G->n > 6 && !c->free;
    const int8_t *set = x.kind == P_SNARE ? k_snare : x.kind == P_KICK ? k_kick
        : x.kind == P_HAT || x.kind == P_RIDE ? (many ? k_hatm : k_hat) : x.drum ? (many ? k_drm : k_dr)
        : x.th ? (bent ? k_thb : k_th) : slid ? k_sl : bent ? k_bent : many ? k_many : k_few;
    int8_t ops[24];
    int    no = 0, tries = 0;
    for (; *set; set++) if (*set != s->op) ops[no++] = *set;
    mg_shuf(R, ops, no);
    for (i = 0; i < (int)sizeof k_last; i++) ops[no++] = k_last[i];

    const int n0 = x.ev->n, p0 = x.ev->npool;
    for (i = 0; i < n0; i++) s_undo.ix[i] = x.ev->ix[i];
    for (i = 0; i < nids; i++) { s_undo.a[i] = a[i]; s_undo.keep[i] = *EV(&x, a[i]); }
    for (int k = 0; k < no; k++) {
        do_op(&x, ops[k]);
        const uint32_t r = x.na ? sig(x.ev, key, a, x.na) : 0;
        if (r && r != q) {
            const int lim = tries++ < 8 ? 8 : 1;
            int rep = 0;
            for (i = 0; i < lim && i < s->hn; i++) rep |= s->h[i] == r;
            if (!rep) { s->op = (uint8_t)ops[k]; return r; }
        }
        x.ev->n = (uint16_t)n0; x.ev->npool = (uint16_t)p0; x.na = nids;
        for (i = 0; i < n0; i++) x.ev->ix[i] = s_undo.ix[i];
        for (i = 0; i < nids; i++) { a[i] = s_undo.a[i]; *EV(&x, a[i]) = s_undo.keep[i]; }
        x.used = used0;
    }
    return q;
}

/* A rare sound is counted by hits: three in their places, the fourth played
 * otherwise, then as before: |--o--|--o--|--o--|---o-|--o--| */
static void hits(mg_comp *c, const uint16_t *own, int nown)
{
    static const int8_t base[7] = { 1, 1, 2, 2, 3, 3, 4 }; /* later earlier pair rest */
    static const double lw[3] = { 6, 1.5, 1.5 };
    static const double off[3][5] = { { .25, .5, .5, .75, 1 }, { -.25, -.5, -.5, -.75, -1 }, { .25, .5, -.5 } };
    mg_list     *ev = &c->ev;
    const double now = c->bar * 4.0;
    for (int o = 0; o < nown; o++) {
        const int  vi = own[o];
        const uint16_t key = c->va.v[vi].key;
        mg_vst    *h = state(c, key);
        mg_rng     R = mg_rng_new(mg_hash_i(hash_key(c, mg_hash_s(c->h0, "ck"), key), c->bar));
        uint64_t   busy = 0;
        if (h->cklim < 0) h->cklim = 3;
        group(ev, c->va.v[vi].id, c->va.v[vi].n, &s_g);
        for (int i = 0; i < s_g.n; i++) if (s_g.g[i].s < 64) busy |= 1ull << s_g.g[i].s;
#define BUSY(s) ((s) >= 0 && (s) < 64 && (busy >> (s) & 1))
#define FREE(g) ((g) >= 0 && (g) < MG_BPB - .1 && !BUSY(slot(g)))
        for (int i = 0; i < s_g.n; i++) {
            const grp   *G = &s_g.g[i];
            const double g = G->g;
            const int    L = h->ckn;
            int          same = 0;
            if (L > 1) {
                const double d = now + g - h->ck[L - 1];
                for (int q = 1; q <= 3; q++) if (L > q && mg_abs(d - (h->ck[L - q] - h->ck[L - q - 1])) < .13) same = 1;
            }
            if (h->ckn == 6) { for (int k = 0; k < 5; k++) h->ck[k] = h->ck[k + 1]; h->ckn = 5; }
            h->ck[h->ckn++] = now + g;
            if (L && !same && L > 2) { h->ckrun = 1; continue; }
            if (++h->ckrun <= h->cklim) continue;
            int8_t ops[7];
            int    no = 0, ok = 0;
            for (int k = 0; k < 7; k++) if (base[k] != h->ckop) ops[no++] = base[k];
            mg_shuf(&R, ops, no);
            for (int k = 0; k < no && !ok; k++) {
                const int op = ops[k];
                if (op == 4) {
                    for (int j = 0; j < G->n; j++) mg_list_del(ev, G->id[j]);
                    ok = 1;
                } else {
                    double w[5];
                    int    n = 0;
                    for (int j = 0; j < (op == 3 ? 3 : 5); j++) if (FREE(g + off[op - 1][j])) w[n++] = off[op - 1][j];
                    const double v = n ? w[mg_idx(&R, n)] : 0;
                    if (v != 0) {
                        const double u = g + v;
                        for (int j = 0; j < G->n; j++) {
                            mg_ev *y = &ev->pool[G->id[j]];
                            y->t = mg_max(0, y->t + mg_swing(c, u) - mg_swing(c, y->g));
                            y->g = u;
                        }
                        if (slot(u) < 64) busy |= 1ull << slot(u);
                        ok = 1;
                        if (op == 3) for (int z = 1; z <= 2; z++) {
                            const double p = z * .25;
                            if (!FREE(u + p)) continue;
                            for (int j = 0; j < G->n; j++) {
                                mg_ev y = ev->pool[G->id[j]];
                                const double g0 = y.g, t0 = y.t;
                                y.g = g0 + p;
                                y.v = (int16_t)mg_max(5, mg_round(y.v * .6));
                                y.a *= .6;
                                y.t = mg_max(0, t0 + mg_swing(c, y.g) - mg_swing(c, g0));
                                (void)mg_list_add(ev, &y);
                            }
                            busy |= 1ull << (slot(u + p) & 63);
                            break;
                        }
                    }
                }
                if (ok) h->ckop = (uint8_t)op;
            }
            if (ok) { static const int8_t lv[3] = { 3, 2, 1 }; h->ckrun = 0; h->cklim = lv[mg_w(&R, lw, 3)]; }
        }
    }
}

/* "Loose hits": no sound is allowed to count time; after two to four equal
 * gaps the next one moves or is not there */
static int gap_same(const mg_comp *c, const mg_vst *h, double t)
{
    const int n = h->ckn;
    if (n < 2) return 0;
    const double d = t - h->ck[n - 1], p = h->ck[n - 1] - h->ck[n - 2];
    return d / c->qps > .55 && mg_abs(d - p) < d * .06;
}
static void unclock(mg_comp *c)
{
    static const double off[8] = { -.75, -.5, .5, .75, 1, -.25, .25 };
    mg_list     *ev = &c->ev;
    mg_voices   *V = &c->va;
    const double now = c->bar * 4.0;
    V->n = 0;
    for (int i = 0; i < ev->n; i++) {
        const mg_ev *e = mg_at(c, i);
        const char  *id = c->tr[e->tr].id;
        if (e->type != MG_NOTE || !((id[0] == 'k' && id[1] == 'i') || (id[0] == 'b' && id[2] == 'o' && id[3] == 'm')
              || (id[0] == 'm' && id[1] == 'e') || (id[0] == 'o' && id[1] == 's'))) continue;
        const uint16_t k = VK(e->tr, c->tr[e->tr].drum ? 128 + e->p : 0);
        int j = vfind(V, k);
        if (j < 0) { if (V->n >= MG_MAXVO) continue; j = V->n++; V->v[j].key = k; V->v[j].n = 0; V->v[j].dead = 0; }
        if (V->v[j].n < MG_VOEV) V->v[j].id[V->v[j].n++] = ev->ix[i];
    }
    for (int v = 0; v < V->n; v++) {
        const uint16_t key = V->v[v].key;
        uint16_t      *id = V->v[v].id;
        const int      n = V->v[v].n;
        mg_vst        *h = state(c, key);
        uint32_t       hh = mg_hash_s(mg_hash_s(c->h0, "ck"), c->tr[key >> 8].id);
        if (key & 255) hh = mg_hash_i(hh, (key & 255) - 128);
        mg_rng R = mg_rng_new(mg_hash_i(hh, c->bar));
        if (!h->ckrun) h->ckrun = 1;
        for (int i = 1; i < n; i++)
            for (int j = i; j > 0 && ev->pool[id[j - 1]].g > ev->pool[id[j]].g; j--) { const uint16_t t = id[j]; id[j] = id[j - 1]; id[j - 1] = t; }
        for (int i = 0; i < n; i++) {
            mg_ev       *x = &ev->pool[id[i]];
            const double L = h->ckn ? h->ck[h->ckn - 1] : -1e9;
            if (mg_abs(now + x->g - L) < .06) continue;
            if (gap_same(c, h, now + x->g) && h->cklim >= 0 && h->ckrun >= h->cklim) {
                int8_t o[7] = { 0, 1, 2, 3, 4, 5, 6 };
                double g = -1;
                mg_shuf(&R, o, 7);
                for (int k = 0; k < 7 && g < 0; k++) {
                    const double t = x->g + off[o[k]];
                    if (!(t >= 0 && t < MG_BPB - .1 && now + t > L + .2) || gap_same(c, h, now + t)) continue;
                    int hit = 0;
                    for (int j = 0; j < n; j++) hit |= j != i && mg_abs(ev->pool[id[j]].g - t) < .1;
                    if (!hit) g = t;
                }
                if (g < 0 || mg_ch(&R, .3)) { mg_list_del(ev, id[i]); continue; }
                x->t = mg_max(0, x->t + g - x->g);
                x->g = g;
            }
            h->ckrun = gap_same(c, h, now + x->g) ? (int16_t)(h->ckrun + 1) : 1;
            if (h->ckrun == 1) h->cklim = (int16_t)mg_i(&R, 1, 3);
            if (h->ckn == 3) { h->ck[0] = h->ck[1]; h->ck[1] = h->ck[2]; h->ckn = 2; }
            h->ck[h->ckn++] = now + x->g;
        }
    }
}

/* The sound decides how it is counted, not the style: a rare one (two a bar at
 * most, 1.35 s apart) is heard as separate hits, a frequent one as a figure.
 * Long pads that follow each other and run-ups to a new section are left. */
static int pick(mg_comp *c, uint16_t *own)
{
    const double now = c->bar * 4.0;
    mg_voices   *V = &c->va;
    int          n = 0, sp[MG_VOEV];
    for (int i = 0; i < V->n; i++) {
        const uint16_t k = V->v[i].key;
        const int      ng = spots(&c->ev, V->v[i].id, V->v[i].n, sp), drum = PART(k) != 0;
        mg_vst        *s = state(c, k);
        const double   g0 = sp[0] / 8.0, g1 = ng > 1 ? sp[1] / 8.0 : 0;
        const double   since = s->hason ? now + g0 - s->on : 4;
        double         d = 0;
        int            alllong = 1, tail = 1, swells = 0;
        const int      tr = c->ev.pool[V->v[i].id[0]].tr;
        for (int j = 0; j < V->v[i].n; j++) {
            const mg_ev *x = &c->ev.pool[V->v[i].id[j]];
            d = mg_max(d, x->d);
            alllong &= x->d >= 4; tail &= x->g + x->d > 4 - .1;
        }
        for (int j = 0; j < c->ev.n; j++) { const mg_ev *x = mg_at(c, j); swells |= x->type == MG_CC && x->v == 11 && x->tr == tr; }
        s->on = now + sp[ng - 1] / 8.0; s->hason = 1;
        if (k == VK_THEME) continue;
        const int lng = !drum && d > since - .6;
        if ((!drum && alllong && (lng || swells)) || (!drum && c->lastbar && g0 > .1 && tail)) { V->v[i].dead = 1; continue; }
        const double gap = mg_max(ng > 1 ? g1 - g0 : 0, ng > 1 ? 4 - g1 + g0 : since);
        if (ng <= 2 && !lng && !swells && gap / c->qps >= 1.35) { own[n++] = (uint16_t)i; V->v[i].dead = 1; }
    }
    return n;
}

void mg_vary_bar(mg_comp *c)
{
    static struct { int vi, need; uint32_t q; mg_rng R; mg_vst *s; } due[MG_MAXVO];
    uint16_t   own[MG_MAXVO];
    int        nown = 0, nd = 0, i;
    const int  loose = c->free;
    mg_voices *V = &c->va;
    s_c = c;
    mg_voices_of(c, &c->ev, V);
    if (loose) {
        for (i = 0; i < V->n; i++) {
            if (PART(V->v[i].key) || V->v[i].key == VK_THEME) continue;
            int all = 1;
            for (int j = 0; j < V->v[i].n; j++) all &= c->ev.pool[V->v[i].id[j]].d >= 4;
            if (all) V->v[i].dead = 1;
        }
    } else nown = pick(c, own);
    for (i = 0; i < 40 && c->vst[i].used; i++) {
        mg_vst *s = &c->vst[i];
        if (!s->st || vfind(V, s->key) >= 0) continue;
        int mine = 0;
        for (int j = 0; j < nown; j++) mine |= V->v[own[j]].key == s->key;
        if (!mine) note(s, 0, 0);
    }
    for (i = 0; i < V->n; i++) {
        if (V->v[i].dead) continue;
        const uint16_t k = V->v[i].key;
        mg_vst        *s = state(c, k);
        if (!s->st) {
            mg_rng r = mg_rng_new(hash_key(c, c->hv, k));
            s->st = 1; s->lim = (int16_t)(1 + (loose ? mg_w(&r, k_free, 4) : mg_w(&r, k_span, 3)));
        }
        const uint32_t q = sig(&c->ev, k, V->v[i].id, V->v[i].n);
        mg_rng    R = mg_rng_new(mg_hash_i(mg_hash_s(hash_key(c, c->h0, k), "|"), c->bar));
        const int run = s->hn && q == s->h[0] ? s->run + 1 : 1;
        int       need = run > 4 ? 9 : run > s->lim ? run - s->lim : 0;
        for (int p = 2; p <= 4; p++) { /* "three the same and one other" must not go round either */
            int m = 0;
            while (m < 12 && m + p - 1 < s->hn && (m ? s->h[m - 1] : q) == s->h[m + p - 1]) m++;
            if (m >= p + 1 && q) { const int w = m >= p + 3 ? 5 : mg_ch(&R, .5) ? 1 : 0; if (w > need) need = w; }
        }
        if (k == VK_THEME && seen(q) && !s->was && mg_ch(&R, .4) && need < 2) need = 2;
        if (!need) { s->was = 0; note(s, q, 0); continue; }
        int j = nd++;
        for (; j > 0 && due[j - 1].need < need; j--) due[j] = due[j - 1];
        due[j].vi = i; due[j].need = need; due[j].q = q; due[j].R = R; due[j].s = s;
    }
    int left = loose ? 2 : 3;
    for (i = 0; i < nd; i++) { /* one or two voices change in a bar, the rest hold the groove */
        mg_vst *s = due[i].s;
        const uint32_t q = due[i].q;
        if (due[i].need < 5 && left <= 0) { s->was = 0; note(s, q, 0); continue; }
        left--;
        const uint32_t r = change(c, V->v[due[i].vi].key, V->v[due[i].vi].id, V->v[due[i].vi].n, q, s, &due[i].R);
        s->was = r != q;
        note(s, r, q);
        if (r != q) s->lim = (int16_t)(1 + (loose ? mg_w(&due[i].R, k_free, 4) : mg_w(&due[i].R, k_span, 3)));
    }
    if (loose) { unclock(c); return; }
    hits(c, own, nown);
    if (nown) {
        uint16_t keys[MG_MAXVO];
        for (i = 0; i < nown; i++) keys[i] = V->v[own[i]].key;
        mg_voices_of(c, &c->ev, V);
        for (i = 0; i < nown; i++) {
            mg_vst   *s = state(c, keys[i]);
            const int w = vfind(V, keys[i]);
            if (!s->st) { s->st = 1; s->lim = 3; }
            note(s, w < 0 ? 0 : sig(&c->ev, keys[i], V->v[w].id, V->v[w].n), 0);
        }
    }
}
