/* MUSICGEN - see mg_player.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg_player.h"

/*
 * The synthesizer plays its queue in order, and what is composed does not come
 * in order: a swell runs on for four bars, and in a crossing two pieces are
 * written one after the other.  Everything waits here, sorted, until the
 * stretch of time it belongs to is complete.
 */
#ifdef MG_SMALL
#define NWAIT 440
#define ROOM  MG_MAXEV          /* free places a bar is written for */
#define SPACE 0
#else
#define NWAIT 1200
#define ROOM  (3 * MG_MAXEV / 2)
#define SPACE 480
#endif
static mg_sev   s_ev[NWAIT];
static uint16_t s_ord[NWAIT], s_free[NWAIT];
static int      s_n;

static void queue_reset(void)
{
    s_n = 0;
    for (int i = 0; i < NWAIT; i++) s_free[i] = (uint16_t)i; /* the first NWAIT - s_n of them are free */
}
static void queue_add(const mg_sev *x)
{
    if (s_n == NWAIT) return;
    const uint16_t id = s_free[NWAIT - 1 - s_n];
    int            j = s_n++;
    s_ev[id] = *x;
    for (; j > 0 && (int32_t)(s_ev[s_ord[j - 1]].f - x->f) > 0; j--) s_ord[j] = s_ord[j - 1];
    s_ord[j] = id;
}
static void queue_send(mg_synth *s, uint32_t due) /* all that is before `due` */
{
    int k = 0;
    while (k < s_n && (int32_t)(s_ev[s_ord[k]].f - due) < 0 && mg_synth_push(s, &s_ev[s_ord[k]])) k++;
    for (int i = 0; i < k; i++) s_free[NWAIT - s_n + i] = s_ord[i];
    s_n -= k;
    for (int i = 0; i < s_n; i++) s_ord[i] = s_ord[i + k];
}

void mg_player_init(mg_player *p, mg_comp *c, mg_synth *s, mg_ev *ev, mg_bank *bank)
{
    uint8_t *z = (uint8_t *)p;
    for (size_t i = 0; i < sizeof *p; i++) z[i] = 0;
    p->c = p->cs[0] = c; p->cs[1] = c + MG_DECKS - 1; p->spare = c + 2; p->s = s; p->bank = bank;
    for (int i = 0; i < MG_DECKS; i++) { p->cs[i]->ev.pool = ev + 2 * i * MG_MAXEV; p->cs[i]->alt.pool = ev + (2 * i + 1) * MG_MAXEV; }
    p->set.arc = 1; p->set.tempo = 1; p->set.smooth = 30; p->set.real = 1;
    queue_reset();
}

static float fade_sec(const mg_player *p)
{
    const float t = p->set.smooth * .1f;
    return t < .3f ? .3f : t > 3 ? 3 : t;
}
static int muted(const mg_player *p, int i)
{
    return p->solo ? !(p->solo >> i & 1) : (int)(p->mutes >> i & 1);
}
static float t_vol(const mg_player *p, const mg_track *t, int i) { return t->vol + (float)p->gain[i]; }
void mg_player_mix(mg_player *p)
{
    for (int i = 0; i < p->c->ntr; i++) {
        mg_synth_mute(p->s, p->deck * MG_DECK + i, muted(p, i));
        mg_synth_vol(p->s, p->deck * MG_DECK + i, t_vol(p, &p->c->tr[i], i));
    }
}

/* writes the piece the settings ask for into a deck */
static mg_comp *compose(mg_player *p, int deck)
{
    char     seed[12];
    int      n = 11;
    uint32_t u = p->set.seed;
    mg_comp *c = p->cs[deck];
    seed[n] = 0;
    do { seed[--n] = (char)('0' + u % 10); u /= 10; } while (u);
    mg_comp_init(c, p->set.style, p->set.sub, seed + n, p->set.free_hits, c->ev.pool, c->alt.pool);
    p->id[deck].style = p->set.style; p->id[deck].sub = p->set.sub; p->id[deck].loose = p->set.free_hits; p->id[deck].real = p->set.real; p->id[deck].voice = p->set.voice; p->id[deck].seed = p->set.seed;
#ifndef MG_SMALL
    if (p->sing && p->set.voice && p->set.style == MG_LOFI) mg_sing_dress(p->sing, c);
#endif
    if (p->bank && p->set.real) (void)mg_bank_dress(p->bank, c, deck);
    return c;
}
#ifndef MG_SMALL
static int same_piece(const mg_player *p, int d)
{
    return p->id[d].style == p->set.style && p->id[d].sub == p->set.sub && p->id[d].loose == p->set.free_hits && p->id[d].real == p->set.real && (p->id[d].voice == p->set.voice || p->set.style != MG_LOFI) && p->id[d].seed == p->set.seed;
}
#endif
static void instrument(mg_player *p, const mg_comp *c, int deck, int beside)
{
    mg_chan ch[MG_MAXTR];
    for (int i = 0; i < c->ntr; i++) {
        const mg_track *t = &c->tr[i];
        ch[i] = (mg_chan){ .syn = t->syn, .tune = t->tune, .alt = t->alt, .alttune = t->alttune, .altvol = t->altvol, .vol = t_vol(p, t, i), .pan = t->pan,
                           .rev = t->rev, .dly = t->dly, .cho = t->cho, .duck = t->duck, .cut = t->cut, .atk = t->atk, .env = t->env, .decay = t->decay,
                           .drum = t->drum, .mono = t->mono, .mute = (uint8_t)muted(p, i) };
    }
    const mg_fx  *f = &c->fx;
    const mg_room r = { (float)f->size, (float)f->decay, (float)f->damp, (float)f->pre, (float)(f->beats * 60 / c->bpm), (float)f->fb, (float)f->dlp,
                        (float)f->lp, (float)f->drive, (float)f->duck, (float)f->gain };
    if (beside) mg_synth_join(p->s, deck, ch, c->ntr, &r); else mg_synth_piece(p->s, ch, c->ntr, &r);
}

void mg_player_prepare(mg_player *p)
{
    if (p->playing) return;
    p->deck = 0; p->c = compose(p, 0);
}
static void begin(mg_player *p)
{
#ifndef MG_SMALL
    if (p->sing) mg_sing_reset(p->sing);
#endif
    p->deck = 0;
    p->c = compose(p, 0);
    p->pieces++;
    instrument(p, p->c, 0, 0);
    p->cur[0] = p->set.intensity; p->cur[1] = p->set.valence; p->cur[2] = p->set.tension;
    queue_reset();
    p->moving = 0; p->next = 0; p->nview = 0; p->bars = 0; p->crossing = p->fresh = p->leaving = p->turned = 0;
    for (int i = 0; i < 8; i++) p->heard[i] = 0;
}

void mg_player_start(mg_player *p)
{
    if (p->playing && mg_synth_faded(p->s) > .01f) {
        if (MG_DECKS > 1 && p->set.smooth && !p->wait) { p->fresh = 1; return; } /* the step finds the moment */
        if (p->wait != 1) mg_synth_fade(p->s, 0, fade_sec(p));
        p->wait = 1;
        return;
    }
    p->playing = 1; p->wait = 2;
    begin(p);
}
void mg_player_restart(mg_player *p)
{
    if (p->playing && mg_synth_faded(p->s) > .01f) {
        if (p->wait != 1) mg_synth_fade(p->s, 0, .4f);
        p->wait = 1; p->fresh = 0;
    } else mg_player_start(p);
}
void mg_player_stop(mg_player *p)
{
    if (!p->playing) return;
    p->playing = 0; p->wait = 0; p->fresh = 0;
    mg_synth_fade(p->s, 0, .5f);
}

/* the mood walks to where it is wanted; the full range takes `smooth` seconds */
static void glide(mg_player *p, float sec)
{
    const float to[3] = { p->set.intensity, p->set.valence, p->set.tension }, range[3] = { 1, 2, 1 };
    int m = 0;
    for (int i = 0; i < 3; i++) {
        const float d = to[i] - p->cur[i], a = mgf_abs(d), st = p->set.smooth ? range[i] * sec / p->set.smooth : 9;
        m |= a > .002f;
        p->cur[i] = a <= st ? to[i] : p->cur[i] + (d > 0 ? st : -st);
    }
    p->moving = m ? 3 : p->moving > 0 ? p->moving - 1 : 0;
}

/* one bar into the queue; returns its length in frames */
static double hand_over(mg_player *p, const mg_comp *c, int deck, double at)
{
    const double k = 60 / c->bpm_out * MG_RATE;
    for (int i = 0; i < c->ev.n; i++) {
        const mg_ev *e = mg_at(c, i);
        mg_sev       x;
        x.f = (uint32_t)(at + e->t * k);
        x.type = e->type; x.tr = (uint8_t)(deck * MG_DECK + e->tr); x.fl = e->fl; x.va = e->va; x.gl = e->gl;
        x.p = (uint8_t)e->p; x.v = (uint8_t)e->v;
        x.d = e->type == MG_NOTE ? (float)(e->d * k) : (float)e->a;
#ifndef MG_SMALL
        if (c->sing && e->tr == c->singer) x.gl = (float)mg_sing_ask(p->sing, e, x.f, mg_synth_frame(p->s));
#else
        (void)p;
#endif
        queue_add(&x);
    }
    return 4 * k;
}
static void show(mg_player *p, const mg_comp *c, double at, double len)
{
    mg_view *v = &p->view[p->bars % MG_NVIEW];
    v->f0 = (uint32_t)at; v->f1 = (uint32_t)(at + len);
    v->bar = c->bar_out; v->sec = c->sec_ptr; v->mode = (int8_t)c->lastmode; v->key = (int8_t)mg_mod(c->keyout, 12); v->bpm = (uint16_t)(c->bpm_out + .5);
    for (int i = 0; i < 13; i++) v->chord[i] = c->ch[0].sym[i];
    p->bars++;
    if (p->nview < MG_NVIEW) p->nview++;
}
static void hear(mg_player *p, const mg_comp *c)
{
    uint32_t m = 0;
    for (int i = 0; i < c->ev.n; i++) { const mg_ev *e = mg_at(c, i); if (e->type == MG_NOTE && !(e->fl & MG_HIDE)) m |= 1u << e->tr; }
    p->heard[c->bar & 7] = m;
}
#ifndef MG_SMALL
static mg_sev level(int deck, int tr, double at, double a, double b, double d, int off)
{
    return (mg_sev){ .f = (uint32_t)at, .type = MGE_LAY, .tr = (uint8_t)(deck * MG_DECK + tr), .p = (uint8_t)(a * 255 + .5), .v = (uint8_t)(b * 255 + .5), .fl = (uint8_t)off, .d = (float)d };
}

/* a bar of one of the two pieces of a crossing */
static void crossed(void *ctx, mg_bridge *b, int isnew, int i, int of)
{
    mg_player     *p = ctx;
    const mg_comp *c = b->c[isnew];
    const int      deck = isnew ? 1 - p->from : p->from;
    const double   at = p->at[isnew], k = 60 / c->bpm_out * MG_RATE;
    (void)i; (void)of;
    for (int j = 0; j < b->ncut; j++) {
        const mg_sev x = { .f = (uint32_t)(at + b->cutt[j] * k), .type = MGE_CUT, .tr = (uint8_t)(deck * MG_DECK), .d = b->cut[j], .gl = b->pit, .v = (uint8_t)b->hang, .fl = (uint8_t)(b->hang >> 8) };
        queue_add(&x);
    }
    for (int t = 0; t < c->ntr; t++) { const mg_sev x = level(deck, t, at, b->la[t], b->lb[t], 4 * k, !isnew); queue_add(&x); }
    p->at[isnew] += hand_over(p, c, deck, at);
    if (isnew == (b->u >= b->q)) show(p, c, at, 4 * k);
    if (isnew) hear(p, c);
}
static void cross_step(mg_player *p, const mg_params *q)
{
    mg_bridge *b = &p->br;
    const int  old = p->from, nw = 1 - old;
    if (b->u == b->q) p->turn = (uint32_t)p->next;
    p->at[0] = p->at[1] = p->next;
    const int done = mg_bridge_next(b, q, crossed, p);
    p->next = p->at[1];
    if (done) {
        const mg_comp *a = b->c[0], *c = b->c[1];
        uint16_t       trs = 0;
        if (b->q >= b->n) p->turn = (uint32_t)p->next;
        for (int t = 0; t < a->ntr; t++) if (a->tr[t].role != MGR_FX && !a->tr[t].drum) trs |= (uint16_t)(1u << t);
        const mg_sev x = { .f = (uint32_t)p->next, .type = MGE_CUT, .tr = (uint8_t)(old * MG_DECK), .d = 0, .gl = trs, .v = (uint8_t)b->hang, .fl = (uint8_t)(b->hang >> 8) };
        queue_add(&x);
        for (int t = 0; t < c->ntr; t++) { const double e = mg_bridge_env(b, 1, t, b->n); if (e < 1) { const mg_sev y = level(nw, t, p->next, e, 1, 3 * MG_RATE, 0); queue_add(&y); } }
        p->crossing = 2;
        p->gone = (uint32_t)p->next + 5 * MG_RATE / 2;
    }
}

#endif

int mg_player_step(mg_player *p)
{
    mg_synth *s = p->s;
    if (!p->playing) return 0;
    if (p->wait == 1) { /* the old piece is on its way out */
        if (mg_synth_faded(s) > 0) return 0;
        p->wait = 2;
        begin(p);
        return 0;
    }
    if (p->wait == 2) {
        if (!mg_synth_taken(s)) return 0;
        p->wait = 0;
        mg_synth_fade(s, 1, 0); /* it is silent now: a rise would only lose the first stroke */
    }
    const uint32_t now = mg_synth_frame(s);
#ifndef MG_SMALL
    if (p->sing && mg_sing_work(p->sing, mg_synth_sine(s))) return 1; /* a little at a time: a finger does not wait for it */
#endif
#ifdef MG_SMALL
    if (p->bars) queue_send(s, (uint32_t)p->next); /* its queue is short: whatever fits, every time */
#else
    if (p->crossing && !p->turned && p->br.u >= p->br.q && (p->br.u > p->br.q || p->crossing == 2) && (int32_t)(now - p->turn) >= 0) { /* from here on the new piece is the one that plays */
        p->turned = 1; p->deck = 1 - p->from; p->c = p->cs[p->deck];
        p->pieces++;
        if (!p->fresh) mg_player_mix(p);
    }
    if (p->crossing == 2 && p->turned) { p->crossing = 0; p->leaving = 1; }
    if (p->leaving && (int32_t)(now - p->gone) >= 0) { p->leaving = 0; }
    /* a new piece was asked for: written at once, begun at the next bar */
    if (p->fresh && !p->crossing && !p->leaving && same_piece(p, p->deck)) p->fresh = 0; /* back to what plays */
    if (p->fresh == 1 && !p->crossing && !p->leaving) {
        p->fresh = 2;
        (void)compose(p, 1 - p->deck);
        return 0;
    }
#endif
    /* about two bars ahead, never less than two seconds */
    if (p->bars > 1 && p->next - now > (p->view[(p->bars - 1) % MG_NVIEW].f1 - p->view[(p->bars - 1) % MG_NVIEW].f0) * 1.0 + MG_RATE * .8) return 0;
    if (s_n > NWAIT - ROOM || mg_synth_space(s) < SPACE) return 0;
    if (p->bars) glide(p, (float)(p->view[(p->bars - 1) % MG_NVIEW].f1 - p->view[(p->bars - 1) % MG_NVIEW].f0) * (1.0f / MG_RATE));
    const mg_params q = { p->cur[0], p->cur[1], p->cur[2], p->set.arc ? 1 : 0, p->set.tempo, p->set.smooth > 0 && p->moving > 0 };
#ifndef MG_SMALL
    if (p->fresh == 2 && p->bars && mg_synth_taken(s)) {
        mg_comp *to = p->cs[1 - p->deck];
        uint32_t used = 0;
        for (int i = 0; i < 8; i++) { used |= p->heard[i]; p->heard[i] = 0; }
        mg_bridge_init(&p->br, p->c, to, 8, &q, used, p->spare);
        instrument(p, to, 1 - p->deck, 1);
        const mg_sev x = { .f = (uint32_t)p->next, .type = MGE_ROOM, .d = (float)(p->br.n * p->br.reps[0] * 240 / p->br.t0 * MG_RATE) };
        queue_add(&x);
        p->fresh = 0; p->crossing = 1; p->turned = 0; p->from = p->deck;
    }
    if (p->crossing == 1) { cross_step(p, &q); queue_send(s, (uint32_t)p->next); return 1; }
    mg_comp *c = p->crossing ? p->br.c[1] : p->c;
#else
    mg_comp *c = p->c;
#endif
    {
        mg_next(c, &q);
        const double len = hand_over(p, c, p->crossing ? 1 - p->from : p->deck, p->next);
        show(p, c, p->next, len); hear(p, c);
        p->next += len;
    }
    queue_send(s, (uint32_t)p->next);
    return 1;
}

const mg_view *mg_player_now(const mg_player *p, float *pos)
{
    const uint32_t f = mg_synth_frame(p->s);
    if (!p->playing || p->wait) return 0;
    for (int i = 0; i < p->nview; i++) {
        const mg_view *v = &p->view[i];
        if (f >= v->f0 && f < v->f1) { if (pos) *pos = (float)(f - v->f0) / (float)(v->f1 - v->f0); return v; }
    }
    return 0;
}
