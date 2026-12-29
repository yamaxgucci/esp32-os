/*
 * QUILT's engine - a song as a file: lines of text, the last of them a sum of
 * all the others, so that one written half is known for what it is.  What is
 * not said is as in a new song; what is not known is stepped over.
 *
 * The places of the knobs (DP_...) are this file's order: new ones go to the
 * end, or old songs change their sound.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include <string.h>

static uint32_t crc(uint32_t c, const char *p, int n)
{
    static const uint32_t k[16] = { 0, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C };
    c = ~c;
    while (n--) { c ^= (uint8_t)*p++; c = k[c & 15] ^ c >> 4; c = k[c & 15] ^ c >> 4; }
    return ~c;
}

/* ---- out ------------------------------------------------------------------------ */

typedef struct { const dw_sink *k; char b[256]; int n, bad; uint32_t sum; } pen;
static void flush(pen *p) { if (p->n) { p->sum = crc(p->sum, p->b, p->n); if (!p->bad && !p->k->put(p->k->arg, p->b, p->n)) p->bad = 1; p->n = 0; } }
static void ch(pen *p, char c) { if (p->n == sizeof p->b) flush(p); p->b[p->n++] = c; }
static void str(pen *p, const char *s) { for (; *s; s++) ch(p, *s == '\n' || *s == '\r' ? ' ' : *s); }
static void num(pen *p, uint32_t v) { char t[12]; int n = 0; do t[n++] = (char)('0' + v % 10); while (v /= 10); ch(p, ' '); while (n) ch(p, t[--n]); }
static void hex(pen *p, uint32_t v, int digits) { while (digits--) ch(p, "0123456789abcdef"[v >> 4 * digits & 15]); }
static void text(pen *p, const char *word, const char *s) { if (!*s) return; str(p, word); ch(p, ' '); str(p, s); ch(p, '\n'); }

int dw_song_write(const dw_song *s, const dw_sink *k)
{
    pen p = { .k = k };
    str(&p, "QUILT 1"); ch(&p, 0x0A);
    text(&p, "name", s->name);
    str(&p, "song"); num(&p, s->tempo); num(&p, s->num); num(&p, s->den); num(&p, s->swing); num(&p, s->loop); num(&p, s->ntr); num(&p, s->nsc); ch(&p, '\n');
    str(&p, "glob "); for (int i = 0; i < DG_N; i++) hex(&p, s->g[i], 2); ch(&p, '\n');
    for (int i = 0; i < DW_FILES; i++) if (s->file[i][0]) { str(&p, "file"); num(&p, (uint32_t)i); ch(&p, ' '); str(&p, s->file[i]); ch(&p, '\n'); }
    for (int t = 0; t < s->ntr; t++) {
        const dw_track *r = &s->tr[t];
        str(&p, "track"); num(&p, (uint32_t)t); num(&p, r->kind); num(&p, r->preset); num(&p, r->mute); num(&p, r->solo); num(&p, r->chan); num(&p, r->prog); num(&p, r->delay); ch(&p, '\n');
        text(&p, "tname", r->name); text(&p, "inst", r->inst); text(&p, "to", r->out);
        str(&p, "knobs "); for (int i = 0; i < DP_N; i++) hex(&p, r->p[i], 2); ch(&p, '\n');
    }
    for (int i = 0; i < s->nsc; i++) {
        str(&p, "scene"); num(&p, (uint32_t)i); num(&p, s->sc[i].rep); num(&p, s->sc[i].bars); ch(&p, ' '); str(&p, s->sc[i].name); ch(&p, '\n');
        for (int t = 0; t < s->ntr; t++) {
            if (s->cell[i][t] >= DW_CLIPS) continue;
            const dw_clip *c = &s->clip[s->cell[i][t]];
            str(&p, "clip"); num(&p, (uint32_t)i); num(&p, (uint32_t)t); num(&p, c->len); ch(&p, '\n');
            for (int n = 0; n < c->n; n++) {
                if (n % 8 == 0) str(&p, "n ");
                hex(&p, c->note[n].at, 4); hex(&p, c->note[n].len, 4); hex(&p, c->note[n].key, 2); hex(&p, c->note[n].vel & 127u, 2);
                if (n % 8 == 7 || n == c->n - 1) ch(&p, '\n');
            }
            for (int n = 0; n < c->nreg; n++) { const dw_region *g = &c->reg[n]; str(&p, "r"); num(&p, g->at); num(&p, g->len); num(&p, g->from); num(&p, g->file); num(&p, g->gain); num(&p, g->loop); ch(&p, '\n'); }
            for (int l = 0; l < DW_LANES; l++) if (c->lane_of[l] != DW_NONE) for (int a = 0; a < DW_STEPS; a += 32) {
                int any = 0;
                for (int n = 0; n < 32; n++) any |= c->lane[l][a + n] != DW_HOLD;
                if (!any) continue;
                str(&p, "l"); num(&p, c->lane_of[l]); num(&p, (uint32_t)a); ch(&p, ' '); for (int n = 0; n < 32; n++) hex(&p, c->lane[l][a + n], 2); ch(&p, '\n');
            }
        }
    }
    flush(&p);
    const uint32_t sum = p.sum;
    str(&p, "end "); hex(&p, sum, 8); ch(&p, '\n');
    flush(&p);
    return !p.bad;
}

/* ---- in ---------------------------------------------------------------------------- */

static uint32_t rnum(const char **q)
{
    const char *p = *q;
    uint32_t    v = 0;
    while (*p == ' ') p++;
    while (*p >= '0' && *p <= '9') v = v * 10 + (uint32_t)(*p++ - '0');
    *q = p;
    return v;
}
static int nib(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
static int rhex(const char **q, int digits, uint32_t *v) /* 0: not there */
{
    const char *p = *q;
    uint32_t    x = 0;
    while (*p == ' ') p++;
    for (; digits; digits--) { const int k = nib(*p); if (k < 0) return 0; x = x << 4 | (uint32_t)k; p++; }
    *q = p; *v = x;
    return 1;
}
static void rtext(char *to, size_t n, const char *p) { size_t i = 0; if (*p == ' ') p++; for (; p[i] && i + 1 < n; i++) to[i] = p[i]; to[i] = 0; }
static const char *is(const char *line, const char *word) { while (*word) if (*line++ != *word++) return NULL; return *line == ' ' || !*line ? line : NULL; }

static void one(dw_song *s, const char *b, int *track, dw_clip **clip)
{
    const char *p;
    uint32_t    v;
    if ((p = is(b, "n")) && *clip) {
        uint32_t at, len, key, vel;
        while (rhex(&p, 4, &at) && rhex(&p, 4, &len) && rhex(&p, 2, &key) && rhex(&p, 2, &vel)) if ((*clip)->n < DW_NOTES) (*clip)->note[(*clip)->n++] = (dw_note){ (uint16_t)at, (uint16_t)len, (uint8_t)key, (uint8_t)vel };
    } else if ((p = is(b, "r")) && *clip) {
        dw_region g = { 0 };
        g.at = (uint16_t)rnum(&p); g.len = (uint16_t)rnum(&p); g.from = rnum(&p); g.file = (uint8_t)rnum(&p); g.gain = (uint8_t)rnum(&p); g.loop = (uint8_t)rnum(&p);
        if ((*clip)->nreg < DW_REGS) (*clip)->reg[(*clip)->nreg++] = g;
    } else if ((p = is(b, "l")) && *clip) {
        const int l = dw_lane_of(*clip, (int)(rnum(&p) & 255), 1);
        uint32_t  a = rnum(&p);
        for (; l >= 0 && a < DW_STEPS && rhex(&p, 2, &v); a++) (*clip)->lane[l][a] = (uint8_t)v;
    } else if ((p = is(b, "clip"))) {
        const uint32_t sc = rnum(&p), t = rnum(&p), len = rnum(&p);
        const int      k = sc < DW_SCENES && t < DW_TRACKS ? dw_clip_new(s, (int)sc, (int)t, (int)len) : -1;
        *clip = k < 0 ? NULL : &s->clip[k];
    } else if ((p = is(b, "knobs")) && *track >= 0) { for (int i = 0; i < DP_N && rhex(&p, 2, &v); i++) s->tr[*track].p[i] = (uint8_t)v; }
    else if ((p = is(b, "tname")) && *track >= 0) rtext(s->tr[*track].name, DW_NAME, p);
    else if ((p = is(b, "inst")) && *track >= 0) rtext(s->tr[*track].inst, DW_PATH, p);
    else if ((p = is(b, "to")) && *track >= 0) rtext(s->tr[*track].out, sizeof s->tr[0].out, p);
    else if ((p = is(b, "track"))) {
        const uint32_t t = rnum(&p), k = rnum(&p);
        *track = -1;
        if (t >= DW_TRACKS || k >= DK_KINDS) return;
        *track = (int)t;
        dw_track_init(s, (int)t, (int)k);
        dw_track *r = &s->tr[t];
        r->preset = (uint8_t)rnum(&p); r->mute = rnum(&p) != 0; r->solo = rnum(&p) != 0; r->chan = (uint8_t)rnum(&p); r->prog = (uint8_t)rnum(&p); r->delay = (uint8_t)rnum(&p);
    } else if ((p = is(b, "scene"))) {
        const uint32_t i = rnum(&p);
        *clip = NULL;
        if (i >= DW_SCENES) return;
        s->sc[i].rep = (uint8_t)rnum(&p); s->sc[i].bars = (uint8_t)rnum(&p); rtext(s->sc[i].name, sizeof s->sc[i].name, p);
    } else if ((p = is(b, "file"))) { const uint32_t i = rnum(&p); if (i < DW_FILES) rtext(s->file[i], DW_PATH, p); }
    else if ((p = is(b, "glob"))) { for (int i = 0; i < DG_N && rhex(&p, 2, &v); i++) s->g[i] = (uint8_t)v; }
    else if ((p = is(b, "name"))) rtext(s->name, sizeof s->name, p);
    else if ((p = is(b, "song"))) { s->tempo = (uint16_t)rnum(&p); s->num = (uint8_t)rnum(&p); s->den = (uint8_t)rnum(&p); s->swing = (uint8_t)rnum(&p); s->loop = rnum(&p) != 0; s->ntr = (uint8_t)rnum(&p); s->nsc = (uint8_t)rnum(&p); }
}
int dw_song_read(dw_song *s, const dw_src *f)
{
    char     b[256], in[256];
    int      n = 0, k = 0, i = 0, first = 1, track = -1, whole = 0;
    uint32_t at = 0, sum = 0, v;
    dw_clip *clip = NULL;
    for (;;) {
        if (i == k) { k = f->read(f->arg, at, in, sizeof in); i = 0; if (k <= 0) break; at += (uint32_t)k; }
        const char c = in[i++];
        if (c == '\r') { sum = crc(sum, &c, 1); continue; }
        if (c != '\n') { if (n < (int)sizeof b - 1) b[n++] = c; continue; }
        b[n] = 0;
        if (first) { if (strcmp(b, "QUILT 1") != 0) return 0; first = 0; dw_song_new(s); }
        else if (!strncmp(b, "end ", 4)) { const char *p = b + 4; whole = rhex(&p, 8, &v) && v == sum; break; }
        else one(s, b, &track, &clip);
        sum = crc(crc(sum, b, n), "\n", 1);
        n = 0;
    }
    if (first) return 0;
    (void)dw_song_ok(s);
    return whole ? 1 : -1;
}
