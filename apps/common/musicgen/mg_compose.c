/* MUSICGEN - sections, intensity, and what a style writes its bar with.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg.h"
#include "mg_sing.h"

mg_rng mg_R(const mg_comp *c, const char *n)
{
    return mg_rng_new(mg_hash_i(mg_hash_s(mg_hash_s(c->h0, n), "@"), c->bar));
}
mg_rng mg_Ri(const mg_comp *c, const char *n, int i)
{
    return mg_rng_new(mg_hash_i(mg_hash_s(mg_hash_i(mg_hash_s(c->h0, n), i), "@"), c->bar));
}
static mg_rng hands(const mg_comp *c)
{
    return mg_rng_new(mg_hash_i(mg_hash_s(c->h0, "hum"), c->bar));
}

double mg_swing(const mg_comp *c, double t)
{
    const double g = c->swinggrid, i = t / g, r = mg_round(i);
    return mg_abs(i - r) < .01 && ((int)r & 1) ? t + g * c->swing : t;
}

void (*mg_breath)(void);
int mg_list_add(mg_list *l, const mg_ev *e)
{
    MG_BREATH();
    if (l->npool >= MG_MAXEV || l->n >= MG_MAXEV) return -1;
    l->pool[l->npool] = *e;
    l->ix[l->n++] = l->npool;
    return l->npool++;
}
void mg_list_del(mg_list *l, int id)
{
    int i = 0;
    while (i < l->n && l->ix[i] != id) i++;
    if (i == l->n) return;
    for (l->n--; i < l->n; i++) l->ix[i] = l->ix[i + 1];
}

static mg_ev s_drop; /* where a note that was not written goes */

mg_ev *mg_n(mg_comp *c, int tr, double t, double d, double p, double v)
{
    const mg_track *T = &c->tr[tr];
    mg_ev e;
    if (!(v > 0)) return &s_drop;
    const double h = T->tight ? 0 : mg_g(&c->hr) * (T->human >= 0 ? (double)T->human : c->human) * c->qps;
    int q = (int)mg_round(p);
    if (!T->drum) { while (q < T->lo) q += 12; while (q > T->hi) q -= 12; }
    e.type = MG_NOTE; e.tr = (uint8_t)tr;
    e.t = mg_max(0, mg_swing(c, t) + h);
    e.d = mg_max(.03, d);
    e.p = (int16_t)q;
    e.v = (int16_t)mg_round(mg_clamp(v * (1 + (T->tight ? 0 : mg_g(&c->hr) * .07)), .04, 1) * 127);
    e.g = t; e.a = mg_clamp(v, 0, 1);
    e.fl = c->inth ? MG_TH : 0; e.va = 0; e.gl = 0;
    const int i = mg_list_add(c->out, &e);
    return i < 0 ? &s_drop : &c->out->pool[i];
}
static void ctl(mg_comp *c, int type, int tr, double t, int cc, double v)
{
    mg_ev e;
    e.type = (uint8_t)type; e.tr = (uint8_t)tr; e.t = t; e.v = (int16_t)cc; e.a = v;
    e.d = e.g = 0; e.p = 0; e.fl = e.va = 0; e.gl = 0;
    (void)mg_list_add(c->out, &e);
}
void mg_cc(mg_comp *c, int tr, double t, int cc, double v) { ctl(c, MG_CC, tr, t, cc, mg_clamp(v, 0, 127)); }
void mg_pb(mg_comp *c, int tr, double t, double v) { ctl(c, MG_PB, tr, t, 0, v); }
void mg_ramp(mg_comp *c, int tr, int cc, double t0, double t1, double a, double b, int n, mg_shape f)
{
    for (int i = 0; i <= n; i++) {
        const double x = (double)i / n;
        mg_cc(c, tr, t0 + (t1 - t0) * x, cc, mg_lerp(a, b, f ? f(x) : x));
    }
}
void mg_bend(mg_comp *c, int tr, double t, double from, double dur)
{
    for (int i = 0; i <= 6; i++) mg_pb(c, tr, t + dur * i / 6, from * mg_pow(1 - i / 6.0, 1.5));
}
double mg_lv(const mg_comp *c, double th, double w)
{
    return c->e < th ? 0 : mg_lerp(.55, 1, mg_clamp((c->e - th) / w, 0, 1));
}
int mg_on(const mg_comp *c, const char *name, double p)
{
    return mg_hash_i(mg_hash_s(c->hs, name), c->sec) / 4294967296.0 < p;
}
int mg_vl(mg_comp *c, int slot, const int8_t *pcs, int np, int lo, int hi, int n, int8_t *out)
{
    int vn = c->mem.vln[slot];
    mg_voice_lead(c->mem.vl[slot], &vn, pcs, np, lo, hi, n);
    c->mem.vln[slot] = (int8_t)vn;
    for (int i = 0; i < n; i++) out[i] = c->mem.vl[slot][i];
    return n;
}
/* X/x/o - strong, plain, soft; a digit sounds once e is above digit/10 */
void mg_pat(mg_comp *c, int tr, int key, const char *s, double vel)
{
    for (int i = 0; i < 16; i++) {
        const char h = s[i];
        double v = 0;
        if (h == 'X') v = 1;
        else if (h == 'x') v = .78;
        else if (h == 'o') v = .42;
        else if (h >= '1' && h <= '9') {
            const double x = (h - '0') / 10.0;
            v = c->e > x ? .5 + .25 * mg_clamp((c->e - x) * 3, 0, 1) : 0;
        }
        if (v != 0) mg_n(c, tr, i * .25, .25 * .9, key, v * vel);
    }
}
int mg_deg(const mg_comp *c, int d) { return mg_deg_semi(&c->sc, d, 7); }
int mg_pcs(const mg_comp *c, int8_t *out)
{
    for (int i = 0; i < c->chord->n; i++) out[i] = (int8_t)mg_mod(c->chord->pcs[i] + c->key, 12);
    return c->chord->n;
}

/* the harmony of a section: different letters, different progressions */
static const mg_prog *get_prog(mg_comp *c, char h, int pool)
{
    static const char *const pn[4] = { "pgdark", "pgminor", "pgmid", "pglight" };
    const int key = (h - 'A') * 4 + pool;
    int i, old = 0;
    for (i = 0; i < 3; i++) if (c->progkey[i] == key) return &c->progs[i];
    for (i = 0; i < 3; i++) if (&c->progs[i] != c->pr) old = i;
    int8_t o[8];
    const int n = c->style->nprogs[pool];
    for (i = 0; i < n; i++) o[i] = (int8_t)i;
    mg_rng R = mg_rng_new(mg_hash_s(c->h0, pn[pool]));
    mg_shuf(&R, o, n);
    c->progkey[old] = (int8_t)key;
    mg_parse_prog(&c->progs[old], c->style->progs[pool][o[mg_mod(h - 'A', n)]]);
    return &c->progs[old];
}

/*
 * A theme keeps the mode it was first heard in, so what a bar remembers is
 * only that mode; the notes sit in a small cache beside it and are made again
 * from the seed if they were pushed out.
 */
static const mg_theme *get_theme(mg_comp *c)
{
    const int h = c->csec->h - 'A', key = h * 4 + c->pool;
    if (c->mem.thmode[h][c->pool] < 0) c->mem.thmode[h][c->pool] = (int8_t)c->mode;
    const int mode = c->mem.thmode[h][c->pool];
    int old = 0;
    for (int i = 0; i < 3; i++) {
        if (c->themes[i].key == key && c->themes[i].mode == mode) { c->themes[i].used = ++c->tick; return &c->themes[i]; }
        if (c->themes[i].used < c->themes[old].used) old = i;
    }
    mg_theme *t = &c->themes[old];
    mg_thcfg  o = c->style->th;
    char      nm[2] = { c->csec->h, 0 };
    if (o.cells == 2 && nm[0] == 'C') o.center = 7; /* the chorus sits higher */
    t->key = (int8_t)key; t->mode = (int8_t)mode; t->used = ++c->tick;
    mg_make_theme(t, mg_hash_s(mg_hash_s(mg_hash_s(c->hs, nm), c->sub), ":"), &o, mode, c->pr);
    return t;
}

int mg_play(mg_comp *c, int tonic, mg_pnote *out)
{
    const mg_theme *th = get_theme(c);
    const double    lo = mg_mod(c->sbt, 8) * 4;
    int             n = 0;
    for (int i = 0; i < th->n; i++) {
        const mg_tnote *q = &th->a[i];
        if (!(q->t >= lo - .001 && q->t < lo + 4 - .001)) continue;
        const mg_chord *ch = mg_chord_at(c, q->t - lo);
        const mg_scale  two = c->nch > 1 ? mg_scale_for(c->mode, ch) : c->sc;
        const int rel = mg_deg_semi(&two, q->deg, 7);
        int       r = rel;
        if (q->strong && !mg_has(ch->pcs, ch->n, mg_mod(rel, 12))) {
            const int x = c->mem.haspv ? c->mem.pv - tonic - rel : 0;
            r = mg_nearest(rel, ch->pcs, ch->n, x > 0 ? 1 : x < 0 ? -1 : 0);
        }
        c->mem.pv = (int16_t)(tonic + r); c->mem.haspv = 1;
        out[n].t = q->t - lo; out[n].d = q->d; out[n].orn = q->orn;
        out[n].strong = q->strong; out[n++].p = tonic + r;
    }
    return n;
}

/* ---- the piece ---------------------------------------------------------- */

static int role_of(const mg_track *t)
{
    static const struct { const char *id; uint8_t r; } k[] = {
        { "a", MGR_PAD }, { "b", MGR_PAD2 }, { "pad", MGR_PAD }, { "pad2", MGR_PAD2 }, { "keys", MGR_PAD }, { "choir", MGR_PAD2 }, { "str", MGR_PAD2 },
        { "low", MGR_BASS }, { "bass", MGR_BASS }, { "sub", MGR_BASS }, { "ost", MGR_ARP }, { "arp", MGR_ARP }, { "seq", MGR_ARP }, { "seq2", MGR_ARP },
        { "303", MGR_ARP }, { "303b", MGR_ARP }, { "gtr", MGR_ARP }, { "stab", MGR_ARP }, { "voice", MGR_LEAD }, { "fig", MGR_LEAD }, { "lead", MGR_LEAD },
        { "bell", MGR_LEAD }, { "mel", MGR_LEAD }, { "ans", MGR_LEAD }, { "pno", MGR_LEAD }, { "bowl", MGR_LEAD }, { "air", MGR_AIR } };
    if (t->drum) return MGR_KIT;
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        int j = 0;
        while (k[i].id[j] && k[i].id[j] == t->id[j]) j++;
        if (k[i].id[j] == t->id[j]) return k[i].r;
    }
    return MGR_FX;
}

static void wipe(void *p, size_t n) { for (uint8_t *b = p; n--;) *b++ = 0; }

void mg_comp_init(mg_comp *c, int style, int sub, const char *seed, int free_hits, mg_ev *pa, mg_ev *pb)
{
    int i;
    wipe(c, sizeof *c);
    c->ev.pool = pa; c->alt.pool = pb;
    c->style = &mg_styles[style]; c->isub = sub; c->sub = c->style->subs[sub];
    for (i = 0; seed[i] && i < 23; i++) c->seed[i] = seed[i];
    c->opt_free = (uint8_t)free_hits; c->opt_vary = c->opt_thin = 1;
    c->hs = mg_hash_s(MG_HASH0, c->seed);
    c->hv = mg_hash_s(mg_hash_s(mg_hash_s(mg_hash_s(c->hs, "|"), c->style->id), "|"), c->sub);
    c->h0 = mg_hash_s(c->hv, "|");
    for (i = 0; i < 8; i++) c->mem.vln[i] = -1;
    for (i = 0; i < 12; i++) c->mem.thmode[i / 4][i % 4] = -1;
    c->mem.figsec = c->mem.boomat = INT32_MIN;
    c->mem.canat = c->mem.cangap = -1;
    for (i = 0; i < 3; i++) { c->themes[i].key = -1; c->progkey[i] = -1; }
    for (i = 0; i < MG_MAXTR; i++) { c->quiet[i] = 9; c->grow[i] = 1; }
    mg_rng R = mg_rng_new(mg_hash_s(c->h0, "piece"));
    (void)mg_i(&R, -5, 6); /* a key the style then chooses itself */
    c->human = .006; c->push = .1; c->swinggrid = .25;
    c->style->make(c, &R);
    for (i = 0; i < c->ntr; i++) c->tr[i].role = (uint8_t)role_of(&c->tr[i]);
    c->pos = -1; c->keyout = c->key;
}

static const mg_section *section(const mg_comp *c, int i)
{
    return i == 0 ? &c->style->form[0] : &c->style->form[1 + (i - 1) % (c->style->nform - 1)];
}
static double sec_e(const mg_section *s, double x)
{
    return s->ek == MGE_CONST ? s->ea : s->ek == MGE_LIN ? s->ea + s->eb * x : s->ea + s->eb * mg_sin(x * MG_PI);
}

double mg_aim(const mg_comp *c, const mg_params *P) { return c->bpm * P->tempo * (1 + (P->intensity - .5) * c->push); }
static const mg_mood *mood(const mg_comp *c, const mg_params *P)
{
    const mg_style *S = c->style;
    int             m = 0;
    while (m < S->nmoods - 1 && !(P->valence < S->moods[m].max)) m++;
    return &S->moods[m];
}
static int mode_in(const mg_mood *m, const mg_params *P) { return P->tension > .6 ? m->tense : m->calm; }
int mg_mode_of(const mg_comp *c, const mg_params *P) { return mode_in(mood(c, P), P); }
const mg_chord *mg_chord_at(const mg_comp *c, double t)
{
    int i = c->nch > 1 ? (int)mg_floor(t / 4 * c->nch) : 0;
    return &c->ch[i >= c->nch ? c->nch - 1 : i];
}

/* Chords from outside: long notes and strong beats go into the chord, short
 * ones into the scale; a note held over a change moves with it. */
static int into(int p, const int8_t *pcs, int n, int key)
{
    static const int8_t d[7] = { 0, -1, 1, -2, 2, -3, 3 };
    for (int i = 0; i < 7; i++) if (mg_has(pcs, n, mg_mod(p + d[i] - key, 12))) return p + d[i];
    return p;
}
static void fit(mg_comp *c)
{
    static uint32_t seen[MG_MAXEV * 2];
    int             ns = 0;
    const double    w = 4.0 / c->nch;
    for (int i = 0; i < c->ev.n; i++) {
        const int id = c->ev.ix[i];
        mg_ev    *x = &c->ev.pool[id];
        if (x->type != MG_NOTE || c->tr[x->tr].role > MGR_LEAD) continue;
        const mg_chord *ch = mg_chord_at(c, mg_min(4 - .01, x->g));
        if (x->d >= .9 || x->g - (int)x->g < .01) x->p = (int16_t)into(x->p, ch->pcs, ch->n, c->key);
        else { const mg_scale sc = mg_scale_for(c->mode, ch); x->p = (int16_t)into(x->p, sc.d, sc.n, c->key); }
        const double end = (mg_floor(x->g / w + .001) + 1) * w;
        const int    nx = (int)mg_round(end / w);
        if (nx < c->nch && x->g + x->d > end + .3 && !mg_has(c->ch[nx].pcs, c->ch[nx].n, mg_mod(x->p - c->key, 12))) {
            mg_ev y = *x;
            y.t = y.g = end; y.d = x->g + x->d - end; y.fl &= (uint8_t)~MG_SLIDE;
            x->d = end - x->g;
            (void)mg_list_add(&c->ev, &y);
        }
        const uint32_t k = (uint32_t)x->tr << 24 | (uint32_t)(x->p & 255) << 16 | (uint32_t)((int)mg_round(x->t * 16) + 256);
        int j = 0;
        while (j < ns && seen[j] != k) j++;
        if (j < ns) { mg_list_del(&c->ev, id); i--; } else if (ns < MG_MAXEV * 2) seen[ns++] = k;
    }
}

void mg_next(mg_comp *c, const mg_params *P) { mg_next_in(c, P, 0, 0); }
void mg_next_in(mg_comp *c, const mg_params *P, double bpm, const mg_harm *H)
{
    static const mg_section cross = { "Переход", "Crossing", 'A', 4, MGE_CONST, MGK_NONE, 0, 0 };
    const mg_style   *S = c->style;
    const int         own = c->sb, sb = H ? H->i : own, key = c->key;
    c->sb = sb; /* what the styles look at; put back at the end */
    if (H) { c->hsec = cross; c->hsec.bars = (uint8_t)(sb - sb % 4 + 4); c->pos++; }
    const mg_section *sec = H ? &c->hsec : section(c, c->sec);
    const double      prog0 = (double)sb / sec->bars;
    const mg_mood    *md = mood(c, P);
    int               i;
    c->mode = H ? H->mode : mode_in(md, P);
    c->pool = md->pool;
    c->sbt = H ? c->pos : sb;
    if (H) c->key = H->key;
    c->pr = NULL;
    c->pr = get_prog(c, sec->h, c->pool);
#define AT(k) (c->pr->ix[mg_mod((k), c->pr->n)])
    const double off = sec_e(sec, prog0) * P->arc;
    const double e = mg_clamp(P->intensity + off * (off < 0 ? mg_lerp(.55, 1, P->intensity) : mg_lerp(1, .6, P->intensity)), 0, 1);
    const double target = mg_aim(c, P);
    c->bpmnow = bpm != 0 ? bpm : c->bpmnow != 0 ? c->bpmnow + mg_clamp(target - c->bpmnow, -c->bpmnow * .03, c->bpmnow * .03) : target;

    if (H) {
        c->nch = H->n; c->ch[0] = H->ch[0]; c->ch[1] = H->ch[1];
        c->nchord = H->hasnext ? &H->next : &c->ch[0];
        c->hold = H->hasnext ? 1 : sec->bars - sb;
        c->fresh = sb == 0;
    } else {
        c->nch = 1; c->ch[0] = c->pr->c[AT(sb)];
        c->nchord = &c->pr->c[AT(sb + 1)];
        c->hold = 1;
        while (c->hold < sec->bars - sb && AT(sb + c->hold) == AT(sb)) c->hold++;
        c->fresh = sb == 0 || AT(sb - 1) != AT(sb);
    }
    c->chord = &c->ch[0];
    c->qps = c->bpmnow / 60;
    c->e = e; c->val = P->valence; c->ten = P->tension;
    c->csec = sec; c->nsec = section(c, c->sec + 1);
    c->first = bpm == 0 && sb == 0; c->lastbar = bpm == 0 && sb == sec->bars - 1;
    c->sc = mg_scale_for(c->mode, c->chord);
    c->inth = 0;
    c->ev.n = c->ev.npool = 0; c->out = &c->ev;
    c->hr = hands(c);
    c->mem0 = c->mem;
    S->bar(c);

    if (c->opt_thin) {
        c->mem1 = c->mem;
        mg_thin(c, e, (sec->ek == MGE_CONST && sec->ea <= -.15 && P->arc > 0) || sec->k == MGK_BREAK,
                (sec_e(c->nsec, 0) - sec_e(sec, 1)) * P->arc);
        c->mem = c->mem1; c->e = e; c->out = &c->ev;
    }
    if (c->opt_vary) mg_vary_bar(c);

    if (H) fit(c);
    if (H || c->warm) { /* where two pieces meet the bed does not start from a whisper */
        for (i = 0; i < c->ev.n; i++) {
            mg_ev *x = &c->ev.pool[c->ev.ix[i]];
            if (x->type == MG_CC && x->v == 11 && x->t < 8 && c->tr[x->tr].role <= MGR_PAD2) x->a = mg_max(x->a, x->t < 4 ? 100 : 86);
        }
        if (!H) c->warm = 0;
    }

#ifndef MG_SMALL
    if (c->sing) mg_sing_bar(c);
#endif
    /* a part that was silent enters softly while the mood is on the move */
    uint32_t seen = 0;
    for (i = 0; i < c->ev.n; i++) if (mg_at(c, i)->type == MG_NOTE) seen |= 1u << mg_at(c, i)->tr;
    for (i = 0; i < c->ntr; i++) {
        if (!(seen >> i & 1)) { if (c->quiet[i] < 200) c->quiet[i]++; continue; }
        if (P->soft && c->quiet[i] >= 4 && c->bar) c->grow[i] = .4;
        else c->grow[i] = mg_min(1, c->grow[i] + .2 * (c->quiet[i] + 1));
        c->quiet[i] = 0;
    }
    for (i = 0; i < c->ev.n; i++) {
        mg_ev *x = &c->ev.pool[c->ev.ix[i]];
        if (x->type != MG_NOTE) continue;
        if (c->grow[x->tr] < 1) x->v = (int16_t)mg_max(1, mg_round(x->v * c->grow[x->tr]));
        if (x->t > 4 + 1e-6) x->t = 4 + 1e-6;
    }
    /* by time, controllers first; stable */
    for (i = 1; i < c->ev.n; i++) {
        const uint16_t id = c->ev.ix[i];
        const mg_ev   *b = &c->ev.pool[id];
        int            j = i;
        for (; j > 0; j--) {
            const mg_ev *a = &c->ev.pool[c->ev.ix[j - 1]];
            if (!(a->t > b->t || (a->t == b->t && a->type == MG_NOTE && b->type != MG_NOTE))) break;
            c->ev.ix[j] = c->ev.ix[j - 1];
        }
        c->ev.ix[j] = id;
    }
    c->bpm_out = c->bpmnow; c->bar_out = c->bar; c->sec_out = c->sec; c->sec_ptr = sec;
    c->keyout = c->key; c->lastkey = c->key; c->lastmode = c->mode; c->lastch = c->ch[c->nch - 1];
    c->key = key; c->sb = own;
    c->bar++;
    if (!H && ++c->sb >= sec->bars) { c->sb = 0; c->sec++; }
}

/* used by mg_thin: the same bar at another intensity, into the spare list */
void mg_try_bar(mg_comp *c, double e)
{
    c->mem = c->mem0;
    c->alt.n = c->alt.npool = 0; c->out = &c->alt;
    c->hr = hands(c);
    c->e = e;
    c->style->bar(c);
}
