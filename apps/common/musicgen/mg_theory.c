/* MUSICGEN - seeded randomness, modes, chords, voice leading, themes.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg.h"

uint32_t mg_hash_s(uint32_t h, const char *s)
{
    while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}
uint32_t mg_hash_i(uint32_t h, int32_t v)
{
    char b[12];
    int  n = 11;
    uint32_t u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    b[n] = 0;
    do { b[--n] = (char)('0' + u % 10u); u /= 10u; } while (u);
    if (v < 0) b[--n] = '-';
    return mg_hash_s(h, b + n);
}

double mg_f(mg_rng *r)
{
    uint32_t t = r->s += 0x6D2B79F5u;
    t = (t ^ (t >> 15)) * (t | 1u);
    t ^= t + (t ^ (t >> 7)) * (t | 61u);
    return (double)(t ^ (t >> 14)) / 4294967296.0;
}
mg_rng mg_rng_new(uint32_t seed)
{
    mg_rng r = { seed };
    for (int i = 0; i < 3; i++) (void)mg_f(&r);
    return r;
}
double mg_r(mg_rng *r, double a, double b) { return a + (b - a) * mg_f(r); }
int mg_i(mg_rng *r, int a, int b) { return a + (int)mg_floor(mg_f(r) * (b - a + 1)); }
int mg_ch(mg_rng *r, double p) { return mg_f(r) < p; }
int mg_idx(mg_rng *r, int n) { return (int)(mg_f(r) * n); }
double mg_g(mg_rng *r)
{
    double s = mg_f(r);
    s += mg_f(r);
    s += mg_f(r);
    return (s - 1.5) / 1.5;
}
int mg_w(mg_rng *r, const double *w, int n)
{
    double s = 0;
    for (int i = 0; i < n; i++) s += w[i];
    double x = mg_f(r) * s;
    for (int i = 0; i < n; i++) { x -= w[i]; if (x < 0) return i; }
    return n - 1;
}
void mg_shuf(mg_rng *r, int8_t *a, int n)
{
    for (int i = n - 1; i > 0; i--) {
        const int j = mg_i(r, 0, i);
        const int8_t t = a[i]; a[i] = a[j]; a[j] = t;
    }
}

static const int8_t k_modes[9][7] = {
    { 0, 1, 3, 5, 6, 8, 10 }, { 0, 1, 3, 5, 7, 8, 10 }, { 0, 1, 4, 5, 7, 8, 10 },
    { 0, 2, 3, 5, 7, 8, 11 }, { 0, 2, 3, 5, 7, 8, 10 }, { 0, 2, 3, 5, 7, 9, 10 },
    { 0, 2, 4, 5, 7, 9, 10 }, { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 4, 6, 7, 9, 11 },
};

/* quality: a list of its own, or the triad plus `add` */
static const struct { const char *q; int8_t add, n, iv[5]; } k_qual[] = {
    { "", 0, 0, { 0 } }, { "5", 0, 2, { 0, 7 } }, { "h7", 0, 4, { 0, 3, 6, 10 } },
    { "sus2", 0, 3, { 0, 2, 7 } }, { "7", 10, 0, { 0 } }, { "maj7", 11, 0, { 0 } },
    { "maj9", 0, 5, { 0, 4, 7, 11, 14 } }, { "m9", 0, 5, { 0, 3, 7, 10, 14 } },
    { "9", 0, 5, { 0, 4, 7, 10, 14 } }, { "7b9", 0, 5, { 0, 4, 7, 10, 13 } },
    { "7alt", 0, 5, { 0, 4, 8, 10, 15 } }, { "add9", 14, 0, { 0 } },
    { "13", 0, 5, { 0, 4, 10, 14, 21 } },
};

static int deg_of(const char **s, int *minor)
{
    static const struct { const char *r; int8_t st; } rom[] = {
        { "iii", 4 }, { "vii", 11 }, { "ii", 2 }, { "iv", 5 }, { "vi", 9 }, { "i", 0 }, { "v", 7 } };
    const char *p = *s;
    int acc = 0;
    if (*p == 'b') { acc = -1; p++; } else if (*p == '#') { acc = 1; p++; }
    *minor = *p >= 'a';
    for (unsigned i = 0; i < sizeof rom / sizeof rom[0]; i++) {
        int k = 0;
        while (rom[i].r[k] && ((p[k] | 32) == rom[i].r[k]) && (p[k] >= 'a') == *minor) k++;
        if (!rom[i].r[k]) { *s = p + k; return mg_mod(rom[i].st + acc, 12); }
    }
    return 0;
}

static void parse_chord(mg_chord *c, const char *s, int len)
{
    char b[13];
    int  minor, m2, i;
    if (len > 12) len = 12;
    for (i = 0; i < len; i++) c->sym[i] = b[i] = s[i];
    c->sym[i] = b[i] = 0;
    char *sl = b;
    while (*sl && *sl != '/') sl++;
    const int hasbass = *sl == '/';
    *sl = 0;
    const char *q = b, *bs = sl + 1;
    c->root = (int8_t)deg_of(&q, &minor);
    c->bass = hasbass ? (int8_t)deg_of(&bs, &m2) : c->root;
    const int8_t tri[3] = { 0, minor ? 3 : 4, 7 };
    c->n = 3;
    for (i = 0; i < 3; i++) c->iv[i] = tri[i];
    for (unsigned k = 0; k < sizeof k_qual / sizeof k_qual[0]; k++) {
        const char *x = q, *y = k_qual[k].q;
        while (*x && *x == *y) { x++; y++; }
        if (*x || *y) continue;
        if (k_qual[k].n) {
            c->n = k_qual[k].n;
            for (i = 0; i < c->n; i++) c->iv[i] = k_qual[k].iv[i];
        } else if (k_qual[k].add) {
            c->iv[c->n++] = k_qual[k].add;
        }
    }
    for (i = 0; i < c->n; i++) c->pcs[i] = (int8_t)mg_mod(c->root + c->iv[i], 12);
}

void mg_parse_prog(mg_prog *p, const char *s)
{
    p->n = p->nc = 0;
    while (*s && p->n < 8) {
        while (*s == ' ') s++;
        const char *e = s;
        while (*e && *e != ' ') e++;
        if (e == s) break;
        if (!(e - s == 1 && *s == '.')) parse_chord(&p->c[p->nc++], s, (int)(e - s));
        p->ix[p->n++] = (int8_t)(p->nc - 1);
        s = e;
    }
}

int mg_has(const int8_t *a, int n, int v)
{
    for (int i = 0; i < n; i++) if (a[i] == v) return 1;
    return 0;
}

/* the mode bent to the chord: neighbours give way to chord notes */
int mg_in_mode(int mode, int p) { for (int i = 0; i < 7; i++) if (k_modes[mode][i] == p) return 1; return 0; }

mg_scale mg_scale_for(int mode, const mg_chord *c)
{
    mg_scale s;
    s.n = 7;
    for (int i = 0; i < 7; i++) s.d[i] = k_modes[mode][i];
    for (int k = 0; k < c->n; k++) {
        const int p = c->pcs[k];
        if (mg_has(s.d, s.n, p)) continue;
        int j, x = 0;
        for (j = 0; j < 2; j++) {
            x = mg_mod(j ? p - 1 : p + 1, 12);
            if (x != 0 && mg_has(s.d, s.n, x) && !mg_has(c->pcs, c->n, x)) break;
        }
        if (j < 2) { for (int i = 0; i < s.n; i++) if (s.d[i] == x) { s.d[i] = (int8_t)p; break; } }
        else if (s.n < 10) s.d[s.n++] = (int8_t)p;
    }
    for (int i = 1; i < s.n; i++)
        for (int j = i; j > 0 && s.d[j - 1] > s.d[j]; j--) { const int8_t t = s.d[j]; s.d[j] = s.d[j - 1]; s.d[j - 1] = t; }
    return s;
}
int mg_deg_semi(const mg_scale *s, int d, int n)
{
    if (n > s->n) n = s->n;
    const int m = mg_mod(d, n);
    return s->d[m] + 12 * ((d - m) / n);
}
int mg_nearest(int p, const int8_t *pcs, int n, int bias)
{
    int best = p, bc = 198; /* halves */
    for (int q = p - 6; q <= p + 6; q++) {
        if (!mg_has(pcs, n, mg_mod(q, 12))) continue;
        const int sg = q > p ? 1 : q < p ? -1 : 0;
        const int c = 2 * (q > p ? q - p : p - q) - (sg == bias ? 1 : 0);
        if (c < bc) { bc = c; best = q; }
    }
    return best;
}

typedef struct {
    int8_t use[5], acc[5], best[5];
    const int8_t *prev;
    int    n, np, lo, hi;
    double bc, mid;
} vl_ctx;

static void vl_go(vl_ctx *x, int i)
{
    if (i < x->n) {
        for (int p = x->lo + mg_mod(x->use[i] - x->lo, 12); p <= x->hi; p += 12) {
            x->acc[i] = (int8_t)p;
            vl_go(x, i + 1);
        }
        return;
    }
    int8_t v[5] = { 0 };
    const int n = x->n;
    for (int k = 0; k < n; k++) {
        int j = k;
        for (; j > 0 && v[j - 1] > x->acc[k]; j--) v[j] = v[j - 1];
        v[j] = x->acc[k];
    }
    double c = 0;
    int    sum = n > 0 ? v[0] : 0;
    for (int k = 1; k < n; k++) {
        const int d = v[k] - v[k - 1];
        sum += v[k];
        if (d == 0) c += 12;
        if (d == 1) c += 5;
        if (d > 9) c += (d - 9) * 1.2;
        if (v[k - 1] < 48 && d < 5) c += 5;
    }
    if (x->np == n)
        for (int k = 0; k < n; k++) {
            const int d = v[k] - x->prev[k];
            c += (d < 0 ? -d : d) * (k == n - 1 ? 1.4 : 1.0);
        }
    c += mg_abs((double)sum / n - x->mid) * (x->np >= 0 ? .5 : 1.5);
    if (c < x->bc) { x->bc = c; for (int k = 0; k < n; k++) x->best[k] = v[k]; }
}

void mg_voice_lead(int8_t *v, int *vn, const int8_t *pcs, int np, int lo, int hi, int n)
{
    vl_ctx x;
    int    m = 0;
    if (np > n) {
        if (np > 3) { /* root and fifth go first */
            int8_t o[5]; int k = 0;
            o[k++] = pcs[1];
            for (int i = 3; i < np; i++) o[k++] = pcs[i];
            o[k++] = pcs[0];
            if (k < 5) o[k++] = pcs[2];
            for (; m < n; m++) x.use[m] = o[m];
        } else for (; m < n; m++) x.use[m] = pcs[m];
    } else for (; m < np; m++) x.use[m] = pcs[m];
    while (m < n) { x.use[m] = pcs[m % np]; m++; }
    x.n = n; x.np = *vn; x.prev = v; x.lo = lo; x.hi = hi;
    x.bc = 1e9; x.mid = (lo + hi) / 2.0;
    vl_go(&x, 0);
    for (int k = 0; k < n; k++) v[k] = x.best[k];
    *vn = n;
}

/* ---- themes: a motif, its development, a phrase; many tried, one kept ---- */

/* rhythms in quarters of a quarter; negative is a rest */
static const int8_t k_cells[3][9][6] = {
    { { 16 }, { 12, 4 }, { 8, 8 }, { 12, 2, 2 }, { -4, 12 }, { 8, 4, 4 }, { 6, 2, 8 }, { -8, 8 } },
    { { 2, 2, 4, 2, 6 }, { -2, 2, 4, 8 }, { -2, 2, 2, 2, 4, 4 }, { 6, 2, -4, 4 }, { -4, 2, 2, 2, 6 }, { 2, 4, 2, -8 }, { -2, 6, 8 } },
    { { 6, 6, 4 }, { 2, 2, 2, 6, 4 }, { 12, 2, 2 }, { 6, 2, 8 }, { 3, 3, 2, 8 }, { 8, 6, 2 }, { 4, 6, 6 } },
};
static const uint8_t k_ncells[3] = { 8, 7, 7 };

typedef struct { int8_t n; struct { double t, d; } a[6]; } cell;

static void get_cell(cell *c, const int8_t *k)
{
    double t = 0;
    c->n = 0;
    for (int i = 0; i < 6 && k[i]; i++) {
        const double d = k[i] * .25;
        if (d > 0) { c->a[c->n].t = t; c->a[c->n++].d = d; }
        t += mg_abs(d);
    }
}
static int near_first(const int *opt, int n, int prev)
{
    int b = opt[0], bd = 99;
    for (int i = 0; i < n; i++) {
        const int d = opt[i] > prev ? opt[i] - prev : prev - opt[i];
        if (d < bd) { bd = d; b = opt[i]; }
    }
    return b;
}

static void candidate(mg_theme *th, mg_rng *R, const mg_thcfg *o, int mode,
                      const mg_prog *prog, const mg_scale *scs)
{
    /* letter * 4 + variant */
    static const int8_t forms[4][4] = { { 0, 1, 4, 8 }, { 0, 4, 0, 8 }, { 0, 1, 2, 8 }, { 0, 4, 1, 8 } };
    static const int8_t leaps[7] = { -4, -3, -2, 2, 3, 4, 3 }, walks[7] = { -1, -1, 1, 1, 0, -1, 1 };
    struct { int8_t has, ns, st[12]; cell cs[2]; } mot[3];
    const int8_t *form = forms[mg_idx(R, 4)];
    const int shape = mg_idx(R, 5); /* arch arch wave fall rise */
    int prev = o->center;
    (void)mode;
    mot[0].has = mot[1].has = mot[2].has = 0;
    th->n = 0;
    for (int u = 0; u < 4; u++) {
        const int base = form[u] >> 2, vr = form[u] & 3, last = u == 3;
        if (!mot[base].has) {
            mot[base].has = 1;
            get_cell(&mot[base].cs[0], k_cells[o->cells][mg_idx(R, k_ncells[o->cells])]);
            get_cell(&mot[base].cs[1], k_cells[o->cells][mg_idx(R, k_ncells[o->cells])]);
            if (base == 2) { mot[2].cs[1].n = 1; mot[2].cs[1].a[0].t = 0; mot[2].cs[1].a[0].d = 3; }
            const int ns = mot[base].cs[0].n + mot[base].cs[1].n;
            int d = 0;
            mot[base].ns = (int8_t)ns;
            for (int i = 0; i < ns; i++) {
                mot[base].st[i] = (int8_t)d;
                const int lp = mg_ch(R, o->cells == 2 ? .32 : .3);
                d += lp ? leaps[mg_idx(R, 7)] : walks[mg_idx(R, 7)];
                d = d < -5 ? -5 : d > 5 ? 5 : d;
            }
        }
        const double x = (u + .5) / 4;
        const double ct = shape < 2 ? mg_sin(mg_min(1, x * 1.25) * MG_PI) * 1.1 - .2
                        : shape == 2 ? mg_sin(x * 9.4) * .6
                        : shape == 3 ? .7 - 1.3 * x : -.5 + 1.4 * x * (x > .85 ? .5 : 1);
        const double target = o->center + ct * o->range * .45;
        int sum = 0, idx = 0;
        for (int i = 0; i < mot[base].ns; i++) sum += mot[base].st[i];
        const int shift = (int)mg_round(target - (double)sum / mot[base].ns);
        for (int b = 0; b < 2; b++) {
            const cell *cs = &mot[base].cs[b];
            const int bar = (u * 2 + b) % prog->n;
            const mg_chord *c = &prog->c[prog->ix[bar]];
            const mg_scale *sc = &scs[prog->ix[bar]];
            for (int i = 0; i < cs->n; i++) {
                const double nt = cs->a[i].t, nd = cs->a[i].d;
                int st = mot[base].st[idx++], opt[5], no;
                if (vr == 1 && b == 1) st = (int)(-st * .5);
                if (vr == 2) st = b ? st + 1 : st;
                int deg = (int)mg_clamp(shift + st, o->center - o->range / 2.0 - 1, o->center + o->range / 2.0 + 1);
                const int strong = nt == 0 || nt == 2 || nd >= 1.5;
#define ISC(d) mg_has(c->pcs, c->n, mg_mod(mg_deg_semi(sc, (d), 10), 12))
                if (strong && !ISC(deg)) {
                    static const int8_t e[4] = { 1, -1, 2, -2 };
                    no = 0;
                    for (int k = 0; k < 4; k++) if (ISC(deg + e[k])) opt[no++] = deg + e[k];
                    if (no) deg = near_first(opt, no, prev);
                }
                if (last && b == 1 && i == cs->n - 1) {
                    static const int8_t e[5] = { 0, 7, 4, 2, -3 };
                    no = 0;
                    for (int k = 0; k < 5; k++) if (ISC(e[k])) opt[no++] = e[k];
                    if (no) deg = near_first(opt, no, prev);
                }
                const double orn = mg_f(R);
                if (th->n < MG_MAXTH) {
                    mg_tnote *q = &th->a[th->n++];
                    q->t = (float)((u * 2 + b) * 4 + nt); q->d = (float)nd;
                    q->deg = (int8_t)deg; q->strong = (int8_t)strong; q->u = (int8_t)u;
                    q->orn = orn; q->chord = (int8_t)ISC(deg);
                }
                prev = deg;
            }
        }
    }
}

static int sgn(int x) { return x > 0 ? 1 : x < 0 ? -1 : 0; }

static double score(const mg_theme *th, int range)
{
    const mg_tnote *a = th->a;
    const int cnt = th->n;
    if (cnt < 4) return -100;
    double s = 0, bad = 0;
    int steps = 0, rep = 0, dir = 0, turns = 0, hi = -99, lo = 99;
    for (int i = 0; i < cnt; i++) { if (a[i].deg > hi) hi = a[i].deg; if (a[i].deg < lo) lo = a[i].deg; }
    for (int i = 1; i < cnt; i++) {
        const int x = a[i].deg - a[i - 1].deg, m = x < 0 ? -x : x;
        if (m == 1) steps++;
        if (m == 0) rep++;
        if (m > 5 && m != 7) bad += 2;
        if (m >= 3 && i + 1 < cnt) {
            const int y = a[i + 1].deg - a[i].deg, my = y < 0 ? -y : y;
            if (sgn(y) == -sgn(x) && my <= 2) s += 1;
            else if (sgn(y) == sgn(x) && my > 2) bad += 1.5;
        }
        if (x && sgn(x) != dir) { if (dir) turns++; dir = sgn(x); }
        if (i > 2 && a[i].deg == a[i - 1].deg && a[i].deg == a[i - 2].deg) bad += 1.5;
        if (!a[i].strong && !a[i].chord && m > 1) bad += .6;
    }
    const double n = cnt - 1, sr = steps / n;
    s -= mg_abs(sr - .55) * 10;
    s -= mg_max(0, rep / n - .2) * 12;
    s -= bad * 1.2;
    s -= mg_max(0, 4 - (hi - lo)) * 2 + mg_max(0, hi - lo - range - 1) * 1.5;
    int peaks = 0, nd = 0; double pos = 0;
    for (int i = 0; i < cnt; i++) {
        if (a[i].deg == hi) { if (!peaks) pos = (double)a[i].t / 32; peaks++; }
        int j = 0;
        while (j < i && a[j].d != a[i].d) j++;
        nd += j == i;
    }
    s += peaks == 1 ? 2 : peaks == 2 ? .7 : -1;
    s -= mg_abs(pos - .62) * 3;
    s -= mg_abs(turns / n - .45) * 5;
    s += nd * .5;
    s += a[cnt - 1].deg == 0 || a[cnt - 1].deg == 7 ? 2 : .5;
    s += a[cnt - 1].d >= 2 ? 1 : 0;
    return s;
}

void mg_make_theme(mg_theme *t, uint32_t seed, const mg_thcfg *o, int mode, const mg_prog *prog)
{
    mg_scale scs[8];
    double bs = -1e9;
    int    best = 0;
    for (int i = 0; i < prog->nc; i++) scs[i] = mg_scale_for(mode, &prog->c[i]);
    for (int k = 0; k <= o->tries; k++) { /* the last turn writes the winner again */
        MG_BREATH();
        mg_rng R = mg_rng_new(mg_hash_i(seed, k < o->tries ? k : best));
        candidate(t, &R, o, mode, prog, scs);
        if (k == o->tries) break;
        const double s = score(t, o->range);
        if (s > bs) { bs = s; best = k; }
    }
}
