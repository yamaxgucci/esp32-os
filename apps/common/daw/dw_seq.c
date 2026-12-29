/*
 * QUILT's engine - what happens in the next chunk: the song's notes, the
 * hands', the clock, and who gets a voice.  Runs in the sound thread before the
 * tracks are made; after it nobody touches the song until the next chunk.
 *
 * Two units.  A place in the song is whole ticks; a moment is 1/256 of a tick,
 * for swing moves things by less than one.  `seen` is the moment up to which
 * everything has been done, so nothing is done twice or missed whatever the
 * tempo turns into.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include "dw_math.h"
#include <string.h>

#define FENCE() __sync_synchronize()
#define NEVER 0xFFFFFFFFu

/* ---- rings ------------------------------------------------------------------ */

int dw_send(dw *d, int ring, int what, int a, int b, int c)
{
    if (d->in[ring].wr - d->in[ring].rd >= DW_RING) return 0;
    volatile dw_cmd *m = &d->in[ring].c[d->in[ring].wr % DW_RING];
    m->what = (uint8_t)what; m->a = (uint8_t)a; m->b = (uint8_t)b; m->c = (uint8_t)c;
    FENCE();
    d->in[ring].wr++;
    return 1;
}
static void out(dw *d, int off, int tr, int st, int d1, int d2)
{
    if (d->mwr - d->mrd >= sizeof d->mq / sizeof d->mq[0]) { d->mlost++; return; }
    d->mq[d->mwr % (sizeof d->mq / sizeof d->mq[0])] = (dw_midi){ d->frame + (uint32_t)off, (uint8_t)tr, (uint8_t)st, (uint8_t)d1, (uint8_t)d2 };
    FENCE();
    d->mwr++;
}
int dw_midi_get(dw *d, dw_midi *m)
{
    if (d->mrd == d->mwr) return 0;
    FENCE();
    *m = d->mq[d->mrd % (sizeof d->mq / sizeof d->mq[0])];
    FENCE();
    d->mrd++;
    return 1;
}
static void told(dw *d, dw_rec r)
{
    if (d->rwr - d->rrd >= sizeof d->rq / sizeof d->rq[0]) return;
    d->rq[d->rwr % (sizeof d->rq / sizeof d->rq[0])] = r;
    FENCE();
    d->rwr++;
}
int dw_rec_get(dw *d, dw_rec *r)
{
    if (d->rrd == d->rwr) return 0;
    FENCE();
    *r = d->rq[d->rrd % (sizeof d->rq / sizeof d->rq[0])];
    FENCE();
    d->rrd++;
    return 1;
}
static int put(dw *d, int t, int off, int what, int a, int b, int v)
{
    dw_tstate *s = &d->t[t];
    if (s->nev >= DW_EVS) return 0;
    s->ev[s->nev++] = (dw_ev){ (uint16_t)off, (uint8_t)what, (uint8_t)a, (uint8_t)b, (uint8_t)v };
    return 1;
}

/* ---- voices -------------------------------------------------------------------- */

static int heard(const dw *d, int t)
{
    int solo = 0;
    for (int i = 0; i < d->s->ntr; i++) solo |= d->s->tr[i].solo;
    return !d->s->tr[t].mute && (!solo || d->s->tr[t].solo);
}
static void cut(dw *d, int off, int i)
{
    if (d->v[i].flags & DV_CUT) return;
    if (put(d, d->v[i].tr, off, DE_CUT, i, 0, 0)) d->v[i].flags |= DV_CUT;
}
/* The one to go: of those let go the quietest, else the oldest of this track,
 * else the oldest.  It fades in a block beside the new one, which is what the
 * spare voices are for.  -1: none can go. */
static const uint8_t k_most[5] = { DW_VOICES, 8, 6, 5, 4 }; /* by dw.thin */
static int least_of(const dw *d, int t, int *sound, int *none)
{
    int on = 0, best = -1, free_ = -1;
    float least = 1e9f;
    for (int i = 0; i < DW_VOICES; i++) {
        const dw_voice *v = &d->v[i];
        if (!v->on) { if (free_ < 0) free_ = i; continue; }
        if (v->flags & DV_CUT) continue;
        on++;
        if (v->on == 1) continue;
        const float w = v->on == 3 ? v->g : 10.0f + (v->tr == t ? 0 : 1000.0f) + (float)(v->age & 0xFFFFF) * 1e-4f;
        if (w < least) { least = w; best = i; }
    }
    *sound = on; *none = free_;
    return best;
}
/* Held notes too, one a turn: those that sound already are what has to be less. */
static void fewer(dw *d)
{
    int on, none;
    if (!d->thin) return;
    const int best = least_of(d, -1, &on, &none);
    if (on > k_most[d->thin] && best >= 0) cut(d, 0, best);
}
static dw_voice *voice(dw *d, int t, int off)
{
    int       on, free_;
    const int best = least_of(d, t, &on, &free_);
    if (on >= (d->limit < k_most[d->thin] ? d->limit : k_most[d->thin]) && best >= 0) cut(d, off, best);
    if (free_ < 0) { d->dropped++; return NULL; }
    dw_voice *v = &d->v[free_];
    const uint32_t rnd = v->rnd;
    memset(v, 0, sizeof *v);
    v->rnd = rnd ? rnd : 0x1234567u * (uint32_t)(free_ + 1);
    v->on = 1;
    v->tr = (uint8_t)t;
    v->wait = (int16_t)off;
    v->age = d->age++;
    return v;
}
static float glide_from(const dw *d, int t, int key) { const dw_tstate *s = &d->t[t]; return s->p[DP_GLIDE] && s->mono >= 0 ? d->v[s->mono].k : (float)key; }

static void on(dw *d, int t, int off, int key, int vel)
{
    dw_tstate      *s = &d->t[t];
    const dw_track *r = &d->s->tr[t];
    if (r->kind == DK_MIDI) { if (heard(d, t)) out(d, off, t, 0x90 | r->chan, key, vel); return; }
    if (r->kind == DK_AUDIO) return;
    const dw_inst *in = r->kind == DK_PCM ? s->inst : NULL;
    if (r->kind == DK_PCM && !in) return;
    const int one = s->p[DP_MODE] && !(in && in->drums);
    if (one) {
        for (int i = 0; i < s->nstack; i++) if (s->stack[i] == key) { memmove(&s->stack[i], &s->stack[i + 1], (size_t)(s->nstack - 1 - i)); s->nstack--; break; }
        if (s->nstack == sizeof s->stack) { memmove(s->stack, s->stack + 1, sizeof s->stack - 1); s->nstack--; }
        s->stack[s->nstack++] = (uint8_t)key;
        const dw_voice *v = s->mono >= 0 ? &d->v[s->mono] : NULL;
        if (v && v->on && v->tr == t && !(v->flags & DV_CUT)) {
            if (r->kind == DK_VA && (v->on < 3 || s->p[DP_MODE] == 1)) { /* the same voice goes on; "one" begins its envelopes anew, "legato" does not */
                if (put(d, t, off, DE_KEY, s->mono, key, s->p[DP_MODE] == 1 || s->nstack == 1 ? vel : 0)) return;
            } else cut(d, off, s->mono);
        }
    }
    if (!in) {
        dw_voice *v = voice(d, t, off);
        if (!v) return;
        v->kind = DK_VA; v->key = (uint8_t)key; v->vel = (uint8_t)vel;
        v->kt = (float)key; v->k = one ? glide_from(d, t, key) : (float)key;
        if (one) s->mono = (int8_t)(v - d->v);
        for (int i = 0; i < 4; i++) v->ph[i] = i == 0 ? 0 : .5f + .5f * dw_rand1(&v->rnd); /* they never begin alike: a chord is not one big wave */
        return;
    }
    int n = 0;
    for (int i = 0; i < in->n && n < 3; i++) {
        const dw_zone *z = &in->z[i];
        if (key < z->lo || key > z->hi || vel < z->vlo || vel > z->vhi) continue;
        if (z->group) for (int k = 0; k < DW_VOICES; k++) if (d->v[k].on && d->v[k].tr == t && d->v[k].kind == DK_PCM && d->v[k].off_by == z->group && d->v[k].wait < off + 1) cut(d, off, k);
        dw_voice *v = voice(d, t, off);
        if (!v) return;
        v->kind = DK_PCM; v->key = (uint8_t)key; v->vel = (uint8_t)vel;
        v->zn = z; v->group = z->group; v->off_by = z->off_by;
        v->kt = (float)key; v->k = one ? glide_from(d, t, key) : (float)key;
        if (one) s->mono = (int8_t)(v - d->v);
        n++;
    }
}
static void off_(dw *d, int t, int off, int key)
{
    dw_tstate      *s = &d->t[t];
    const dw_track *r = &d->s->tr[t];
    if (r->kind == DK_MIDI) { out(d, off, t, 0x80 | r->chan, key, 0); return; }
    if (r->kind == DK_AUDIO) return;
    if (s->nstack) {
        int i = 0;
        while (i < s->nstack && s->stack[i] != key) i++;
        if (i == s->nstack) return;
        const int top = i == s->nstack - 1;
        memmove(&s->stack[i], &s->stack[i + 1], (size_t)(s->nstack - 1 - i));
        s->nstack--;
        if (!top) return;
        if (s->nstack && r->kind == DK_VA && s->mono >= 0) { (void)put(d, t, off, DE_KEY, s->mono, s->stack[s->nstack - 1], 0); return; } /* back to the one still held */
        if (s->mono >= 0 && r->kind == DK_VA) { (void)put(d, t, off, DE_OFF, 0, 1, s->mono); return; }
    }
    (void)put(d, t, off, DE_OFF, key, 0, 0);
}
static void quiet(dw *d, int t, int off) /* what the song holds is let go */
{
    dw_tstate *s = &d->t[t];
    for (int i = 0; i < 16; i++) if (s->held[i].on) { s->held[i].on = 0; off_(d, t, off, s->held[i].key); }
    if (d->s->tr[t].kind == DK_AUDIO) (void)put(d, t, off, DE_REGOFF, 0, 0, 0);
}

/* ---- the song -------------------------------------------------------------------- */

static uint32_t warp(const dw *d, uint32_t tick)
{
    const uint32_t s = d->s->swing;
    if (!s) return tick << 8;
    const uint32_t p = tick % (2 * DW_STEP), e = s * (DW_STEP / 2 * 256) / 100, w = DW_STEP * 256;
    return ((tick - p) << 8) + (p < DW_STEP ? p * (w + e) / DW_STEP : w + e + (p - DW_STEP) * (w - e) / DW_STEP);
}
static void clip_begin(dw *d, int t)
{
    dw_tstate *s = &d->t[t];
    s->clip = d->s->cell[d->scene][t];
    s->base = 0; s->ni = 0; s->regs = 0; s->step = -1;
    memset(s->ovp, DW_NONE, sizeof s->ovp);
}
static void scene_begin(dw *d, int sc)
{
    d->scene = sc;
    d->bar = (uint32_t)dw_bar(d->s);
    d->len = (uint32_t)dw_scene_len(d->s, sc);
    d->seen = 0;
    for (int t = 0; t < DW_TRACKS; t++) clip_begin(d, t);
}
static void hands_stop(dw *d, uint32_t now)
{
    for (int i = 0; i < 12; i++) if (d->down[i].on) {
        d->down[i].on = 0;
        const uint32_t len = now - d->down[i].began;
        told(d, (dw_rec){ 0, d->down[i].tr, d->down[i].clip, d->down[i].key, d->down[i].vel, d->down[i].at, (uint16_t)(len < 1 ? 1 : len > DW_MAXLEN ? DW_MAXLEN : len) });
    }
}
static void stop(dw *d, int off)
{
    if (!d->playing) return;
    for (int t = 0; t < d->s->ntr; t++) { quiet(d, t, off); memset(d->t[t].ovp, DW_NONE, DW_LANES); }
    hands_stop(d, d->round + (uint32_t)(d->pos >> 32));
    d->playing = 0; d->count = 0;
    if (d->clock) out(d, off, 255, 0xFC, 0, 0);
}
static void scene_over(dw *d, int off)
{
    const int was = d->scene;
    for (int t = 0; t < d->s->ntr; t++) quiet(d, t, off);
    d->round += d->len;
    if (d->next >= 0 && d->next < d->s->nsc) { d->rep = 0; const int n = d->next; d->next = -1; scene_begin(d, n); return; }
    if (d->song && ++d->rep >= d->s->sc[was].rep) {
        d->rep = 0;
        int n = was + 1;
        while (n < d->s->nsc && dw_scene_empty(d->s, n)) n++;
        if (n >= d->s->nsc) {
            for (n = 0; n < d->s->nsc && dw_scene_empty(d->s, n); n++) {}
            if (!d->s->loop || n >= d->s->nsc) { d->pos = 0; stop(d, off); d->over = 1; return; }
        }
        scene_begin(d, n);
        return;
    }
    scene_begin(d, was);
}
/* the frame of the chunk a moment falls on: the first one not before it */
static int frame_of(const dw *d, int off, uint32_t moment)
{
    const uint64_t at = (uint64_t)moment << 24;
    if (at <= d->pos) return off;
    const int f = off + (int)((at - d->pos + d->inc - 1) / d->inc);
    return f < DW_CHUNK ? f : DW_CHUNK - 1;
}
static void click(dw *d, int off, int strong)
{
    if (d->s->g[DG_CLICK] == 0 && d->count <= 0) return;
    d->click = 1 + off;
    d->clinc = (strong ? 1760.0f : 1175.0f) * d->per;
}
static void beats(dw *d, int off, uint32_t lim)
{
    const uint32_t beat = d->bar / d->s->num;
    for (uint32_t k = (d->seen + beat * 256 - 1) / (beat * 256) * beat; k * 256 < lim; k += beat) click(d, frame_of(d, off, k * 256), k % d->bar == 0);
    if (d->clock && d->count <= 0) for (uint32_t k = (d->seen + 4 * 256 - 1) / (4 * 256) * 4; k * 256 < lim; k += 4) out(d, frame_of(d, off, k * 256), 255, 0xF8, 0, 0);
}
static void track_window(dw *d, int t, int off, uint32_t lim)
{
    dw_tstate     *s = &d->t[t];
    const int      kind = d->s->tr[t].kind;
    const int      k = d->s->cell[d->scene][t];
    if (k != s->clip) { /* a clip was put here or taken away while it plays */
        quiet(d, t, off);
        s->clip = (uint8_t)k; s->ni = 0; s->regs = 0; s->step = -1; s->base = 0;
        memset(s->ovp, DW_NONE, sizeof s->ovp);
        if (k < DW_CLIPS) { const uint32_t n = d->s->clip[k].len; s->base = (d->seen >> 8) / n * n; s->regs = s->base == d->seen >> 8 ? 0 : ~0u; }
    }
    dw_clip *c = k < DW_CLIPS ? &d->s->clip[k] : NULL;
    if (c && s->base + c->len <= d->seen >> 8 && s->base + c->len < d->len) { const uint32_t n = c->len; s->base = (d->seen >> 8) / n * n; s->ni = 0; } /* it has been made shorter */
    /* somebody may have put a note before the place it stands at, or taken one away */
    if (c && ((s->ni > 0 && (s->ni > c->n || warp(d, s->base + c->note[s->ni - 1].at) >= d->seen)) || (s->ni < c->n && warp(d, s->base + c->note[s->ni].at) < d->seen)))
        for (s->ni = 0; s->ni < c->n && warp(d, s->base + c->note[s->ni].at) < d->seen;) s->ni++;
    for (int guard = 0; guard < 400; guard++) {
        uint32_t ton = NEVER, toff = NEVER, tend = NEVER, treg = NEVER;
        int      ioff = 0, ireg = 0;
        for (int i = 0; i < 16; i++) if (s->held[i].on && s->held[i].end < toff) { toff = s->held[i].end; ioff = i; }
        if (c) {
            if (s->ni < c->n && c->note[s->ni].at < c->len) ton = warp(d, s->base + c->note[s->ni].at);
            if (s->base + c->len < d->len) tend = warp(d, s->base + c->len);
            if (kind == DK_AUDIO) for (int i = 0; i < c->nreg; i++) if (!(s->regs >> i & 1) && c->reg[i].at < c->len && s->base + c->reg[i].at < d->len && (s->base + c->reg[i].at) * 256 < treg) { treg = (s->base + c->reg[i].at) * 256; ireg = i; }
        }
        if (toff <= ton && toff <= tend && toff < lim) { s->held[ioff].on = 0; off_(d, t, frame_of(d, off, toff), s->held[ioff].key); continue; }
        if (tend <= ton && tend <= treg && tend < lim) { s->base += c->len; s->ni = 0; s->regs = 0; continue; }
        if (treg < lim) {
            const dw_region *g = &c->reg[ireg];
            const uint32_t   end = c->len < d->len - s->base ? c->len : d->len - s->base;
            uint32_t         n = end - g->at;
            const int        f = frame_of(d, off, treg);
            if (g->len && g->len < n) n = g->len;
            s->regs |= 1u << ireg;
            if (s->nrq < 2 && put(d, t, f, DE_REG, s->nrq, 0, 0)) { s->rq[s->nrq] = *g; s->rleft[s->nrq++] = (int32_t)(((uint64_t)n << 32) / d->inc); }
            continue;
        }
        if (ton >= lim) break;
        dw_note *n = &c->note[s->ni++];
        if (n->vel & 128) { n->vel &= 127; continue; } /* it was put here a moment ago by the hand that played it */
        const int f = frame_of(d, off, ton);
        uint32_t  end = s->base + n->at + n->len;
        if (end > s->base + c->len) end = s->base + c->len;
        if (end > d->len) end = d->len;
        int h = 0, first = 0;
        for (int i = 0; i < 16; i++) { if (s->held[i].on && s->held[i].key == n->key) { s->held[i].on = 0; off_(d, t, f, n->key); } if (s->held[i].on && s->held[i].end < s->held[first].end) first = i; }
        while (h < 16 && s->held[h].on) h++;
        if (h == 16) { h = first; off_(d, t, f, s->held[h].key); }
        s->held[h].on = 1; s->held[h].key = n->key; s->held[h].end = warp(d, end);
        on(d, t, f, n->key, n->vel);
    }
    /* the knobs, once a sixteenth */
    if (c) {
        const int step = (int)((d->seen >> 8) - s->base) / DW_STEP;
        if (step != s->step && step >= 0 && step < DW_STEPS) {
            s->step = (int16_t)step;
            for (int l = 0; l < DW_LANES; l++) {
                const uint8_t v = c->lane_of[l] == DW_NONE ? DW_HOLD : c->lane[l][step];
                if (c->lane_of[l] == DW_NONE) s->ovp[l] = DW_NONE;
                if (v == DW_HOLD) continue;
                if (kind == DK_MIDI) {
                    if (c->lane_of[l] == 128) out(d, off, t, 0xE0 | d->s->tr[t].chan, v == 64 ? 0 : v >= 127 ? 127 : 0, v);
                    else out(d, off, t, 0xB0 | d->s->tr[t].chan, c->lane_of[l] & 127, v & 127);
                } else { s->ovp[l] = c->lane_of[l]; s->ov[l] = v; }
            }
        }
    }
}
static void window(dw *d, int off, uint32_t lim)
{
    beats(d, off, lim);
    if (d->count <= 0) for (int t = 0; t < d->s->ntr; t++) track_window(d, t, off, lim);
    d->seen = lim;
}
static void song(dw *d)
{
    d->inc = ((uint64_t)d->s->tempo * DW_PPQ << 32) / (600u * d->rate);
    int off = 0;
    if (d->count <= 0) { d->bar = (uint32_t)dw_bar(d->s); d->len = (uint32_t)dw_scene_len(d->s, d->scene); } /* they may have been changed */
    while (off < DW_CHUNK && d->playing) {
        uint32_t end = d->count > 0 ? (uint32_t)d->count : d->len;
        if (d->count <= 0 && d->next >= 0 && d->atbar) { const uint32_t b = ((uint32_t)(d->pos >> 32) / d->bar + 1) * d->bar; if (b < end) end = b; }
        const uint64_t last = (uint64_t)end << 32;
        uint32_t       n = (uint32_t)(DW_CHUNK - off);
        int            over = 0;
        if (last <= d->pos) { n = 0; over = 1; } /* it has been made shorter than where we are */
        else if (d->inc * n >= last - d->pos) { n = (uint32_t)((last - d->pos + d->inc - 1) / d->inc); over = 1; }
        const uint64_t to = d->pos + d->inc * n;
        window(d, off, over ? end * 256 : (uint32_t)((to + 0xFFFFFF) >> 24));
        off += (int)n;
        d->pos = over ? (to > last ? to - last : 0) : to;
        if (d->pos >= d->inc && over) d->pos = 0;
        if (!over) continue;
        const int f = off < DW_CHUNK ? off : DW_CHUNK - 1;
        if (d->count > 0) { d->count = 0; scene_begin(d, d->scene); if (d->clock) out(d, f, 255, 0xFA, 0, 0); }
        else { d->len = end; scene_over(d, f); }
    }
    d->tick = (uint32_t)(d->pos >> 32);
}

/* ---- the hands ----------------------------------------------------------------------- */

static void hand(dw *d, int t, int key, int vel)
{
    const uint32_t now = d->round + (uint32_t)(d->pos >> 32);
    if (vel) {
        d->held[key >> 3] |= (uint8_t)(1u << (key & 7));
        on(d, t, 0, key, vel);
        const int k = d->t[t].clip;
        if (d->rec && d->playing && d->count <= 0 && k < DW_CLIPS && d->s->cell[d->scene][t] == k) {
            const int      len = d->s->clip[k].len;
            const int32_t  late = (int32_t)(((uint64_t)(uint32_t)d->late * d->inc) >> 32);
            int32_t        at = (int32_t)(d->pos >> 32) - (int32_t)d->t[t].base - late;
            while (at < 0) at += len;
            for (int i = 0; i < 12; i++) if (!d->down[i].on) {
                d->down[i].on = 1; d->down[i].key = (uint8_t)key; d->down[i].tr = (uint8_t)t; d->down[i].clip = (uint8_t)k; d->down[i].vel = (uint8_t)vel;
                d->down[i].at = (uint16_t)(at % len); d->down[i].began = now;
                break;
            }
        }
        return;
    }
    d->held[key >> 3] &= (uint8_t)~(1u << (key & 7));
    for (int i = 0; i < 12; i++) if (d->down[i].on && d->down[i].key == key && d->down[i].tr == t) {
        d->down[i].on = 0;
        const uint32_t len = now - d->down[i].began;
        told(d, (dw_rec){ 0, (uint8_t)t, d->down[i].clip, (uint8_t)key, d->down[i].vel, d->down[i].at, (uint16_t)(len < 1 ? 1 : len > DW_MAXLEN ? DW_MAXLEN : len) });
    }
    if (d->pedal && d->s->tr[t].kind != DK_MIDI) { d->pedalled[key >> 3] |= (uint8_t)(1u << (key & 7)); return; }
    off_(d, t, 0, key);
}
static void pedal(dw *d, int t, int down)
{
    d->pedal = (uint8_t)down;
    if (d->s->tr[t].kind == DK_MIDI) { out(d, 0, t, 0xB0 | d->s->tr[t].chan, 64, down ? 127 : 0); return; }
    if (down) return;
    for (int k = 0; k < 128; k++) if (d->pedalled[k >> 3] >> (k & 7) & 1) if (!(d->held[k >> 3] >> (k & 7) & 1)) off_(d, t, 0, k);
    memset(d->pedalled, 0, sizeof d->pedalled);
}
static void take(dw *d)
{
    for (int r = 0; r < 2; r++) while (d->in[r].rd != d->in[r].wr) {
        FENCE();
        const dw_cmd m = *(const dw_cmd *)&d->in[r].c[d->in[r].rd % DW_RING];
        const int    t = m.a < d->s->ntr ? m.a : 0;
        switch (m.what) {
        case DC_PLAY:
            stop(d, 0);
            d->song = m.b; d->rep = 0; d->next = -1; d->over = 0; d->round = 0; d->pos = 0;
            scene_begin(d, m.a < d->s->nsc ? m.a : 0);
            d->count = m.c ? dw_bar(d->s) : 0;
            d->playing = 1;
            if (d->clock && !d->count) out(d, 0, 255, 0xFA, 0, 0);
            break;
        case DC_STOP: stop(d, 0); break;
        case DC_SCENE: if (d->playing) d->next = m.a < d->s->nsc ? m.a : -1; else d->scene = m.a < d->s->nsc ? m.a : 0; break;
        case DC_NOTE: hand(d, t, m.b & 127, m.c & 127); break;
        case DC_PEDAL: pedal(d, t, m.b); break;
        case DC_BEND: d->t[t].bend = (float)(m.b << 7 | m.c) * (1.0f / 8192) - 1; if (d->s->tr[t].kind == DK_MIDI) out(d, 0, t, 0xE0 | d->s->tr[t].chan, m.c, m.b); break;
        case DC_WHEEL: d->t[t].wheel = (float)m.b * (1.0f / 127); if (d->s->tr[t].kind == DK_MIDI) out(d, 0, t, 0xB0 | d->s->tr[t].chan, 1, m.b); break;
        case DC_KNOB: /* the knob itself has been turned in the song already */
            if (d->rec && d->playing && d->count <= 0 && d->t[t].clip < DW_CLIPS)
                told(d, (dw_rec){ 1, (uint8_t)t, d->t[t].clip, m.b, m.c, (uint16_t)(((uint32_t)(d->pos >> 32) - d->t[t].base) / DW_STEP), 0 });
            for (int l = 0; l < DW_LANES; l++) if (d->t[t].ovp[l] == m.b) d->t[t].ov[l] = m.c; /* the hand is above the lane until its next step */
            break;
        case DC_TELL: d->t[t].sent[0] = 0; break;
        case DC_QUIET: case DC_CUT:
            for (int i = 0; i < d->s->ntr; i++) { quiet(d, i, 0); d->t[i].nstack = 0; if (d->s->tr[i].kind == DK_MIDI) { out(d, 0, i, 0xB0 | d->s->tr[i].chan, 64, 0); out(d, 0, i, 0xB0 | d->s->tr[i].chan, m.what == DC_CUT ? 120 : 123, 0); } }
            for (int i = 0; i < DW_VOICES; i++) if (d->v[i].on) { if (m.what == DC_CUT) cut(d, 0, i); else (void)put(d, d->v[i].tr, 0, DE_OFF, d->v[i].key, 0, 0); }
            memset(d->pedalled, 0, sizeof d->pedalled); d->pedal = 0;
            break;
        default: break;
        }
        FENCE();
        d->in[r].rd++;
    }
}
/* A MIDI track's own settings, when the other end does not know them yet.
 * `sent` begins as what every synthesizer begins with, and those are not said. */
static void tell(dw *d, int t)
{
    const dw_track *r = &d->s->tr[t];
    uint8_t        *s = d->t[t].sent;
    if (!s[0]) { s[0] = 1; s[1] = 255; s[2] = 100; s[3] = 64; memset(s + 4, 255, DP_KNOBS); }
    if (r->prog != 255 && r->prog != s[1]) { s[1] = r->prog; out(d, 0, t, 0xC0 | r->chan, r->prog, 0); }
    if (r->p[DP_VOL] != s[2]) { s[2] = r->p[DP_VOL]; out(d, 0, t, 0xB0 | r->chan, 7, s[2]); }
    if (r->p[DP_PAN] != s[3]) { s[3] = r->p[DP_PAN]; out(d, 0, t, 0xB0 | r->chan, 10, s[3]); }
    for (int i = 0; i < DP_KNOBS; i++) if (r->p[DP_CCV + i] != 255 && r->p[DP_CCV + i] != s[4 + i]) { s[4 + i] = r->p[DP_CCV + i]; out(d, 0, t, 0xB0 | r->chan, r->p[DP_CCN + i] & 127, s[4 + i]); }
}

void dwi_seq(dw *d)
{
    for (int t = 0; t < DW_TRACKS; t++) { d->t[t].nev = 0; d->t[t].nrq = 0; memcpy(d->t[t].p, d->s->tr[t].p, DP_N); }
    fewer(d);
    take(d);
    for (int t = 0; t < d->s->ntr; t++) if (d->s->tr[t].kind == DK_MIDI) tell(d, t);
    if (d->playing) song(d);
    for (int t = 0; t < d->s->ntr; t++) {
        dw_tstate *s = &d->t[t];
        memcpy(s->p, d->s->tr[t].p, DP_N);
        for (int l = 0; l < DW_LANES; l++) if (s->ovp[l] < DP_N) s->p[s->ovp[l]] = s->ov[l];
        const float v = heard(d, t) ? (float)s->p[DP_VOL] * (1.0f / 100) : 0, x = (float)(s->p[DP_PAN] - 64) * (1.0f / 63);
        s->wr = v * v * (x < 0 ? 1 + dw_max(x, -1) : 1);
        s->wl = v * v * (x > 0 ? 1 - dw_min(x, 1) : 1);
    }
}

/* ---- what the hands played, into the song ------------------------------------------------ */

int dw_rec_take(dw *d, dw_undo *u, int grid)
{
    dw_rec r;
    int    did = 0;
    if (!d->rec) d->marked = DW_NONE;
    while (dw_rec_get(d, &r)) {
        if (r.clip >= DW_CLIPS || !d->s->clip[r.clip].used) continue;
        dw_clip *c = &d->s->clip[r.clip];
        if (d->marked != r.clip && u) { dw_mark(u, d->s, r.clip); d->marked = r.clip; } /* a run of notes is taken back at once */
        if (d->lock) d->lock(d->lock_arg, 1);
        if (r.what == 0) {
            int at = r.at, len = r.len;
            if (grid > 1) { at = (at + grid / 2) / grid * grid; if (at >= c->len) at = 0; len = (len + grid / 2) / grid * grid; if (len < grid) len = grid - 1; }
            /* its place may still be ahead of what plays, and then it would sound a second time */
            const int now = (int)d->tick - (int)d->t[r.tr].base, near = d->playing && d->t[r.tr].clip == r.clip && at >= now && at <= now + grid + 2;
            (void)dw_note_add(d->s, c, at, len, r.key, (r.vel ? r.vel : 1) | (near ? 128 : 0));
        } else dw_lane_set(c, dw_lane_of(c, r.key, 1), r.at, r.vel);
        if (d->lock) d->lock(d->lock_arg, 0);
        did = 1;
    }
    return did;
}
