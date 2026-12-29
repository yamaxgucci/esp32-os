/*
 * wt - a patch as text, so that a file of it can be read, mended and sent.
 *
 *   MORPH 1
 *   name=Glass pad
 *   osc1=w:saw(x)*(1-w)+sqr(x)*w        a formula of x and w;  p: one of n and w
 *   osc2=f0:A:\WAVE\VOICE.WAV           a file, and the length of a cycle (0: find it)
 *   sample=A:\WAVE\RAIN.WAV
 *   f1.cut=520                          numbers that differ from the first ones
 *   lfo1=80a0c0...  or  lfo1=s80a0...   32 heights; s: held, not led
 *   mod=lfo1>f1.cut 35 bi via wheel
 *
 * A line it does not know is passed over: a file of a later version still
 * opens.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "wt_osc.h"

static void copy(char *to, int most, const char *s, int n)
{
    int i = 0;
    for (; i < n && i < most - 1 && s[i]; i++) to[i] = s[i];
    to[i] = 0;
}
static int same(const char *s, int n, const char *w)
{
    int i = 0;
    while (i < n && w[i] && w[i] == s[i]) i++;
    return i == n && !w[i];
}
static int number(const char **s, const char *e, int *v)
{
    int minus = 0, any = 0, x = 0;
    while (*s < e && **s == ' ') ++*s;
    if (*s < e && (**s == '-' || **s == '+')) minus = *(*s)++ == '-';
    while (*s < e && **s >= '0' && **s <= '9') { if (x < 1000000) x = x * 10 + **s - '0'; ++*s; any = 1; }
    *v = minus ? -x : x;
    return any;
}
static int word(const char **s, const char *e, const char **w)
{
    while (*s < e && **s == ' ') ++*s;
    *w = *s;
    while (*s < e && **s != ' ' && **s != '>') ++*s;
    return (int)(*s - *w);
}
static int src(const char *w, int n) { for (int i = 0; i < WT_NSRC; i++) if (same(w, n, wt_src_key[i])) return i; return 0; }

void wt_preset_init(wt_preset *t)
{
    wt_patch_init(&t->p);
    copy(t->name, sizeof t->name, "New", 9);
    for (int i = 0; i < 2; i++) { t->osc[i].kind = WTS_WAVE; t->osc[i].size = 0; copy(t->osc[i].text, sizeof t->osc[i].text, "mix(sin(t),saw(x),w)", 99); }
    t->sample[0] = 0;
    t->p.v[WP_A_POS] = 1000; t->p.v[WP_B_POS] = 1000;
}
int wt_preset_read(wt_preset *t, const char *s, int n)
{
    const char *end = s + n;
    int         slot = 0;
    if (n < 7 || !same(s, 6, "MORPH ")) return 0;
    wt_preset_init(t);
    t->p.v[WP_A_POS] = t->p.v[WP_B_POS] = 0;
    while (s < end) {
        const char *e = s, *k = s;
        while (e < end && *e != '\n' && *e != '\r') e++;
        while (k < e && *k != '=') k++;
        const int kn = (int)(k - s);
        const char *v = k + 1;
        if (k < e) {
            int x;
            if (same(s, kn, "name")) copy(t->name, sizeof t->name, v, (int)(e - v));
            else if (same(s, kn, "sample")) copy(t->sample, sizeof t->sample, v, (int)(e - v));
            else if (kn == 4 && same(s, 3, "osc") && (s[3] == '1' || s[3] == '2')) {
                wt_source *o = &t->osc[s[3] - '1'];
                if (v < e) {
                    o->kind = *v == 'p' ? WTS_PARTIALS : *v == 'f' ? WTS_WAV : WTS_WAVE; v++;
                    x = 0; (void)number(&v, e, &x); o->size = (int16_t)wt_clampi(x, 0, 8192);
                    if (v < e && *v == ':') copy(o->text, sizeof o->text, v + 1, (int)(e - v - 1));
                }
            } else if (kn == 4 && same(s, 3, "lfo") && s[3] >= '1' && s[3] <= '4') {
                wt_shape *h = &t->p.shape[s[3] - '1'];
                h->steps = v < e && *v == 's'; if (h->steps) v++;
                for (int i = 0; i < WT_SHAPE && v + 1 < e; i++) {
                    int y = 0;
                    for (int j = 0; j < 2; j++, v++) y = y << 4 | (*v >= '0' && *v <= '9' ? *v - '0' : (*v | 32) >= 'a' && (*v | 32) <= 'f' ? (*v | 32) - 'a' + 10 : 0);
                    h->y[i] = (uint8_t)y;
                }
            } else if (same(s, kn, "mod")) {
                const char *w;
                int         m = word(&v, e, &w);
                wt_slot     q = { 0, 0, 0, 0, 0 };
                q.src = (uint8_t)src(w, m);
                if (v < e && *v == '>') v++;
                m = word(&v, e, &w);
                const int d = wt_param_by_key(w, m);
                x = 0; (void)number(&v, e, &x); q.depth = (int8_t)wt_clampi(x, -100, 100);
                while ((m = word(&v, e, &w)) > 0) { if (same(w, m, "bi")) q.flags |= WT_BIPOLAR; else if (same(w, m, "via")) { m = word(&v, e, &w); q.via = (uint8_t)src(w, m); } else if (v < e && *v == '>') v++; }
                if (q.src && d >= 0 && wt_params[d].full && slot < WT_SLOTS) { q.dst = (uint8_t)d; t->p.slot[slot++] = q; }
            } else {
                const int i = wt_param_by_key(s, kn);
                if (i >= 0 && number(&v, e, &x)) t->p.v[i] = (int16_t)wt_clampi(x, wt_params[i].least, wt_params[i].most);
            }
        }
        s = e;
        while (s < end && (*s == '\n' || *s == '\r')) s++;
    }
    return 1;
}

typedef struct { char *p; int n, most; } sink;
static void put(sink *o, const char *s) { for (; *s; s++, o->n++) if (o->n < o->most) o->p[o->n] = *s; }
static void num(sink *o, int v)
{
    char t[12];
    int  n = 11;
    const int minus = v < 0;
    t[n] = 0;
    if (minus) v = -v;
    do { t[--n] = (char)('0' + v % 10); v /= 10; } while (v);
    if (minus) t[--n] = '-';
    put(o, t + n);
}
int wt_preset_write(const wt_preset *t, char *to, int most)
{
    sink       o = { to, 0, most };
    wt_patch   first;
    static const char hex[] = "0123456789abcdef";
    wt_patch_init(&first);
    put(&o, "MORPH 1\nname="); put(&o, t->name); put(&o, "\n");
    for (int i = 0; i < 2; i++) {
        put(&o, i ? "osc2=" : "osc1="); put(&o, t->osc[i].kind == WTS_WAV ? "f" : t->osc[i].kind == WTS_PARTIALS ? "p" : "w");
        if (t->osc[i].size) num(&o, t->osc[i].size);
        put(&o, ":"); put(&o, t->osc[i].text); put(&o, "\n");
    }
    if (t->sample[0]) { put(&o, "sample="); put(&o, t->sample); put(&o, "\n"); }
    for (int i = 0; i < WT_NP; i++) if (t->p.v[i] != first.v[i]) { put(&o, wt_params[i].key); put(&o, "="); num(&o, t->p.v[i]); put(&o, "\n"); }
    for (int i = 0; i < 4; i++) {
        const wt_shape *h = &t->p.shape[i];
        int             other = h->steps != first.shape[i].steps;
        for (int j = 0; j < WT_SHAPE; j++) other |= h->y[j] != first.shape[i].y[j];
        if (!other) continue;
        char k[6] = { 'l', 'f', 'o', (char)('1' + i), '=', 0 }, y[3] = { 0, 0, 0 };
        put(&o, k); if (h->steps) put(&o, "s");
        for (int j = 0; j < WT_SHAPE; j++) { y[0] = hex[h->y[j] >> 4]; y[1] = hex[h->y[j] & 15]; put(&o, y); }
        put(&o, "\n");
    }
    for (int i = 0; i < WT_SLOTS; i++) {
        const wt_slot q = t->p.slot[i];
        if (!q.src || q.src >= WT_NSRC || q.dst >= WT_NP || !wt_params[q.dst].full) continue;
        put(&o, "mod="); put(&o, wt_src_key[q.src]); put(&o, ">"); put(&o, wt_params[q.dst].key); put(&o, " "); num(&o, q.depth);
        if (q.flags & WT_BIPOLAR) put(&o, " bi");
        if (q.via && q.via < WT_NSRC) { put(&o, " via "); put(&o, wt_src_key[q.via]); }
        put(&o, "\n");
    }
    if (o.n >= most) return 0;
    to[o.n] = 0;
    return o.n;
}
