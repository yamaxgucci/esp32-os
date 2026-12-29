/*
 * QUILT's engine - standard MIDI files, both ways.
 *
 * In: format 0 and 1.  Every channel of every track becomes a track here, the
 * busiest first when there are more than fit; channel 10 gets the drums.  The
 * song is cut into scenes of equal length, short enough for the notes of the
 * fullest place and long enough that all of it fits.  One tempo: the first.
 *
 * Out: format 1, the scenes in their order with their repeats.  An audio track
 * has nothing to say there.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include <string.h>

/* ---- in ------------------------------------------------------------------------------ */

typedef struct { const dw_src *f; uint32_t at, end; uint8_t b[256]; uint32_t from; int have; } eye;
static int byte(eye *e)
{
    if (e->at >= e->end) return -1;
    if (e->at < e->from || e->at >= e->from + (uint32_t)e->have) { e->from = e->at; e->have = e->f->read(e->f->arg, e->at, e->b, sizeof e->b); if (e->have <= 0) { e->have = 0; e->end = e->at; return -1; } }
    return e->b[e->at++ - e->from];
}
static uint32_t big(eye *e, int n) { uint32_t v = 0; while (n--) v = v << 8 | (uint32_t)(byte(e) & 255); return v; }
static uint32_t var(eye *e) { uint32_t v = 0; for (int i = 0; i < 4; i++) { const int c = byte(e); if (c < 0) break; v = v << 7 | (uint32_t)(c & 127); if (!(c & 128)) break; } return v; }

typedef struct { int trk, ch, notes, prog, to; char name[DW_NAME]; } voice;
#define MOST 32
typedef struct {
    dw_song *s; dw_smf_told *t;
    uint32_t div;
    voice    v[MOST]; int nv;
    uint32_t last; uint32_t tempo; int num, den;
    int      slice; /* ticks of a scene; 0: only looking */
} job;

static voice *of(job *j, int trk, int ch)
{
    for (int i = 0; i < j->nv; i++) if (j->v[i].trk == trk && j->v[i].ch == ch) return &j->v[i];
    if (j->nv == MOST) return NULL;
    j->v[j->nv] = (voice){ .trk = trk, .ch = ch, .prog = -1, .to = -1 };
    return &j->v[j->nv++];
}
static void note(job *j, voice *v, uint32_t at, uint32_t end, int key, int vel)
{
    if (!v) return;
    if (!j->slice) { v->notes++; if (end > j->last) j->last = end; return; }
    if (v->to < 0) { j->t->lost++; return; }
    const uint32_t sc = at / (uint32_t)j->slice;
    if (sc >= DW_SCENES) { j->t->lost++; return; }
    const int k = j->s->cell[sc][v->to] < DW_CLIPS ? j->s->cell[sc][v->to] : dw_clip_new(j->s, (int)sc, v->to, j->slice);
    if (k < 0 || dw_note_add(j->s, &j->s->clip[k], (int)(at % (uint32_t)j->slice), (int)(end > at ? end - at : 1), key, vel ? vel : 1) < 0) j->t->lost++;
    else j->t->notes++;
}
static void through(job *j, const dw_src *f, uint32_t size)
{
    eye e = { .f = f, .at = 8, .end = size };
    const uint32_t fmt = big(&e, 2), nt = big(&e, 2), div = big(&e, 2);
    (void)fmt;
    j->div = div && !(div & 0x8000) ? div : 96;
    uint32_t next = 14;
    for (uint32_t t = 0; t < nt && next + 8 <= size; t++) {
        e.at = next; e.end = size;
        const uint32_t id = big(&e, 4), n = big(&e, 4);
        next = n > size - e.at ? size : e.at + n;
        if (id != 0x4D54726B) { t--; continue; }
        e.end = next;
        uint64_t now = 0;
        int      st = 0;
        char     name[DW_NAME] = "";
        static struct { uint32_t at; uint8_t key, ch, vel; } down[64];
        int      nd = 0;
        while (e.at < e.end) {
            now += var(&e);
            const uint32_t at = (uint32_t)((now * DW_PPQ + j->div / 2) / j->div);
            int c = byte(&e), d1;
            if (c < 0) break;
            if (c & 128) { if (c < 0xF0) st = c; d1 = c < 0xF0 ? byte(&e) : 0; } else { d1 = c; c = st; }
            if (c >= 0xF0) {
                if (c == 0xFF) {
                    const int      m = byte(&e);
                    const uint32_t l = var(&e), to = e.at + l;
                    if (m == 0x51 && l == 3) { const uint32_t us = big(&e, 3); if (!j->slice) { j->t->tempos++; if (!j->tempo && us) j->tempo = 600000000u / us; } }
                    else if (m == 0x58 && l >= 2) { const int a = byte(&e), b = byte(&e); if (!j->num && a > 0 && b >= 1 && b <= 4) { j->num = a; j->den = 1 << b; } }
                    else if (m == 3) for (uint32_t i = 0; i < l && i + 1 < sizeof name; i++) { const int x = byte(&e); name[i] = (char)(x < 32 || x > 126 ? '_' : x); name[i + 1] = 0; }
                    if (m == 0x2F) break;
                    e.at = to < e.at ? e.end : to;
                } else e.at += var(&e);
                continue;
            }
            if (!c || d1 < 0) break;
            const int hi = c & 0xF0, chan = c & 15;
            if (hi == 0xC0) { voice *v = of(j, (int)t, chan); if (v && v->prog < 0) v->prog = d1 & 127; continue; }
            if (hi == 0xD0) continue;
            const int d2 = byte(&e) & 127;
            d1 &= 127;
            if (hi != 0x90 && hi != 0x80) continue;
            voice *v = of(j, (int)t, chan);
            if (v && !v->name[0]) memcpy(v->name, name, sizeof name);
            for (int i = 0; i < nd; i++) if (down[i].ch == chan && down[i].key == d1) {
                note(j, v, down[i].at, at, d1, down[i].vel);
                for (int q = i; q + 1 < nd; q++) down[q] = down[q + 1];
                nd--;
                break;
            }
            if (hi == 0x90 && d2) { if (nd < 64) { down[nd].at = at; down[nd].key = (uint8_t)d1; down[nd].ch = (uint8_t)chan; down[nd++].vel = (uint8_t)d2; } else j->t->lost++; }
        }
        for (int i = 0; i < nd; i++) note(j, of(j, (int)t, down[i].ch), down[i].at, down[i].at + DW_STEP, down[i].key, down[i].vel); /* never let go */
    }
}
static int sound_of(int prog) /* the nearest of ours to a General MIDI number */
{
    static const char *const k[16] = { "Electric piano", "Bells", "Organ", "Plucks", "Bass guitar", "Strings", "Choir", "Saw lead", "Fifth", "Whistle", "Saw lead", "Warm cloud", "Glacier", "Plucks", "Beacon", "Wind" };
    for (int i = 0; i < dw_npresets; i++) if (!strcmp(dw_presets[i].en, k[prog >> 3 & 15])) return i;
    return 0;
}
int dw_smf_read(dw_song *s, const dw_src *f, uint32_t size, dw_smf_told *t)
{
    static job j;
    uint8_t    h[14];
    memset(t, 0, sizeof *t);
    memset(&j, 0, sizeof j);
    if (f->read(f->arg, 0, h, 14) != 14 || memcmp(h, "MThd", 4)) return 0;
    j.s = s; j.t = t;
    through(&j, f, size);
    if (!j.last) return 0;
    dw_song_new(s);
    s->tempo = (uint16_t)(j.tempo < 200 ? (j.tempo ? 200 : 1200) : j.tempo > 3000 ? 3000 : j.tempo);
    if (j.num && j.num <= 2 * j.den) { s->num = (uint8_t)j.num; s->den = (uint8_t)j.den; }
    s->loop = 0;
    const int bar = dw_bar(s);
    t->bars = (int)((j.last + (uint32_t)bar - 1) / (uint32_t)bar);
    int each = 4; /* bars a scene */
    while (each * bar < DW_MAXLEN && (t->bars + each - 1) / each > DW_SCENES * 3 / 4 && each * 2 * bar <= DW_MAXLEN) each *= 2;
    while (each > 1 && each * bar > DW_MAXLEN) each /= 2;
    for (s->ntr = 0; s->ntr < DW_TRACKS;) { /* the busiest */
        voice *b = NULL;
        for (int i = 0; i < j.nv; i++) if (j.v[i].to == -1 && j.v[i].notes && (!b || j.v[i].notes > b->notes)) b = &j.v[i];
        if (!b) break;
        b->to = -2;
        s->ntr++;
    }
    int n = 0;
    for (int i = 0; i < j.nv; i++) if (j.v[i].to == -2) { /* and in the order they have in the file */
        j.v[i].to = n;
        dw_preset_put(s, n, j.v[i].ch == 9 ? 19 : sound_of(j.v[i].prog < 0 ? 0 : j.v[i].prog), 1);
        if (j.v[i].name[0]) memcpy(s->tr[n].name, j.v[i].name, DW_NAME);
        n++;
    }
    s->nsc = (uint8_t)((t->bars + each - 1) / each > DW_SCENES ? DW_SCENES : (t->bars + each - 1) / each);
    j.slice = each * bar;
    through(&j, f, size);
    for (int i = 0; i < s->nsc; i++) s->sc[i].bars = (uint8_t)(i == s->nsc - 1 && t->bars % each ? t->bars % each : each);
    (void)dw_song_ok(s);
    return 1;
}

/* ---- out --------------------------------------------------------------------------------- */

typedef struct { const dw_sink *k; int bad; uint32_t n; uint8_t b[128]; int have; } pen; /* k NULL: only the length */
static void flush(pen *p) { if (p->have && p->k && !p->bad && !p->k->put(p->k->arg, p->b, p->have)) p->bad = 1; p->have = 0; }
static void put(pen *p, int c) { p->n++; if (!p->k) return; if (p->have == sizeof p->b) flush(p); p->b[p->have++] = (uint8_t)c; }
static void pbig(pen *p, uint32_t v, int n) { while (n--) put(p, (int)(v >> 8 * n & 255)); }
static void pvar(pen *p, uint32_t v) { for (int i = 3; i > 0; i--) if (v >> 7 * i) put(p, (int)(v >> 7 * i & 127) | 128); put(p, (int)(v & 127)); }
static void meta(pen *p, int what, const void *d, int n) { put(p, 0); put(p, 0xFF); put(p, what); pvar(p, (uint32_t)n); for (int i = 0; i < n; i++) put(p, ((const uint8_t *)d)[i]); }

static void out_track(const dw_song *s, int t, int chan, pen *p)
{
    const dw_track *r = &s->tr[t];
    struct { uint32_t end; uint8_t key; } h[32];
    int      nh = 0;
    uint32_t now = 0, base = 0;
    meta(p, 3, r->name, (int)strlen(r->name));
    if (r->kind == DK_MIDI && r->prog != 255) { put(p, 0); put(p, 0xC0 | chan); put(p, r->prog); }
    #define TO(when) do { pvar(p, (when) - now); now = (when); } while (0)
    #define ENDS(lim) for (;;) { int m = -1; for (int i = 0; i < nh; i++) if (h[i].end <= (lim) && (m < 0 || h[i].end < h[m].end)) m = i; if (m < 0) break; TO(h[m].end); put(p, 0x80 | chan); put(p, h[m].key); put(p, 0); h[m] = h[--nh]; }
    for (int sc = 0; sc < s->nsc; sc++) {
        if (dw_scene_empty(s, sc)) continue;
        const uint32_t len = (uint32_t)dw_scene_len(s, sc);
        for (int q = 0; q < s->sc[sc].rep; q++, base += len) {
            if (s->cell[sc][t] >= DW_CLIPS) continue;
            const dw_clip *c = &s->clip[s->cell[sc][t]];
            for (uint32_t lap = 0; lap < len; lap += c->len) for (int i = 0; i < c->n; i++) {
                if (c->note[i].at >= c->len || lap + c->note[i].at >= len) break;
                const uint32_t at = base + lap + c->note[i].at;
                uint32_t end = at + c->note[i].len;
                if (end > base + lap + c->len) end = base + lap + c->len;
                if (end > base + len) end = base + len;
                ENDS(at);
                for (int k = 0; k < nh; k++) if (h[k].key == c->note[i].key) { TO(at); put(p, 0x80 | chan); put(p, h[k].key); put(p, 0); h[k] = h[--nh]; break; }
                if (nh == 32) continue;
                TO(at); put(p, 0x90 | chan); put(p, c->note[i].key); put(p, c->note[i].vel & 127);
                h[nh].end = end; h[nh++].key = c->note[i].key;
            }
        }
    }
    ENDS(0xFFFFFFFFu);
    meta(p, 0x2F, "", 0);
}
int dw_smf_write(const dw_song *s, const dw_sink *k)
{
    pen p = { .k = k };
    int nt = 1, chan = 0;
    for (int t = 0; t < s->ntr; t++) nt += s->tr[t].kind != DK_AUDIO;
    pbig(&p, 0x4D546864, 4); pbig(&p, 6, 4); pbig(&p, 1, 2); pbig(&p, (uint32_t)nt, 2); pbig(&p, DW_PPQ, 2);
    const uint32_t us = 600000000u / s->tempo;
    const uint8_t  tm[3] = { (uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us }, sg[4] = { s->num, (uint8_t)(s->den == 2 ? 1 : s->den == 4 ? 2 : s->den == 8 ? 3 : 4), 24, 8 };
    for (int pass = 0; pass < 2; pass++) {
        static uint32_t n;
        pen q = { .k = NULL }, *w = pass ? &p : &q;
        if (pass) { pbig(&p, 0x4D54726B, 4); pbig(&p, n, 4); }
        meta(w, 3, s->name, (int)strlen(s->name)); meta(w, 0x51, tm, 3); meta(w, 0x58, sg, 4); meta(w, 0x2F, "", 0);
        n = q.n;
    }
    for (int t = 0; t < s->ntr; t++) {
        if (s->tr[t].kind == DK_AUDIO) continue;
        int ch;
        if (s->tr[t].kind == DK_MIDI) ch = s->tr[t].chan;
        else if (s->tr[t].kind == DK_PCM && (!strcmp(s->tr[t].inst, "*0") || !strcmp(s->tr[t].inst, "*1"))) ch = 9;
        else { ch = chan++; if (chan == 9) chan++; }
        pen q = { .k = NULL };
        out_track(s, t, ch, &q);
        pbig(&p, 0x4D54726B, 4); pbig(&p, q.n, 4);
        out_track(s, t, ch, &p);
    }
    flush(&p);
    return !p.bad;
}
