/* MUSICGEN - see mg_bridge.h.  The numbers are weights found by ear and by
 * host/bridge.mjs; the order of additions is that of the browser version.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg_bridge.h"

static const char *const k_rn[2][12] = {
    { "I", "bII", "II", "bIII", "III", "IV", "#IV", "V", "bVI", "VI", "bVII", "VII" },
    { "i", "bii", "ii", "biii", "iii", "iv", "#iv", "v", "bvi", "vi", "bvii", "vii" } };

static void chord_in(mg_chord *o, mg_triad t, int key)
{
    static mg_prog p;
    mg_parse_prog(&p, k_rn[t.minor][mg_mod(t.r - key, 12)]);
    *o = p.c[0];
}
static void tri(int8_t *o, mg_triad t) { o[0] = (int8_t)mg_mod(t.r, 12); o[1] = (int8_t)mg_mod(t.r + (t.minor ? 3 : 4), 12); o[2] = (int8_t)mg_mod(t.r + 7, 12); }
static int outside(mg_triad t, int key, int mode) /* notes of the triad the key does not have */
{
    int8_t p[3];
    int    n = 0;
    tri(p, t);
    for (int i = 0; i < 3; i++) n += !mg_in_mode(mode, mg_mod(p[i] - key, 12));
    return n;
}
static int travel(mg_triad x, mg_triad y) /* semitones the three voices walk */
{
    int8_t a[3], b[3];
    int    best = 99;
    tri(a, x); tri(b, y);
    for (int k = 0; k < 3; k++) {
        int s = 0;
        for (int i = 0; i < 3; i++) { const int d = mg_mod(b[(i + k) % 3] - a[i], 12); s += d < 12 - d ? d : 12 - d; }
        if (s < best) best = s;
    }
    return best;
}
static double step(mg_triad x, mg_triad y)
{
    if (x.r == y.r) return x.minor == y.minor ? 7 : 4;
    const int d = mg_mod(y.r - x.r, 12);
    return travel(x, y) * .7 + (d == 5 ? -.8 : d == 7 ? -.3 : d == 6 ? 2 : 0);
}
static double dom(mg_triad c, int kb, int mode) /* how well it leads home */
{
    const int d = mg_mod(c.r - kb, 12);
    if (mg_in_mode(mode, 1)) return d == 1 && !c.minor ? 0 : d == 10 && c.minor ? .5 : d == 5 ? 1.5 : 6;
    return d == 7 ? (c.minor ? 1 : 0) : d == 10 && !c.minor ? .7 : d == 5 ? 1.2 : 6;
}
static int minor_mode(int m) { return mg_in_mode(m, 3) && !mg_in_mode(m, 4); }
static mg_triad all(int i) { return (mg_triad){ i / 2, i & 1 }; }

static double cost(const mg_bridge *b, mg_triad c, int j, int kb, int mb)
{
    const int    n = b->m, ka = mg_mod(b->kkey, 12), end = j == n - 1;
    const double x = (double)(j + 1) / (n + 1);
    return outside(c, b->kkey, b->kmode) * 3.2 * mg_pow(1 - x, 1.5) + (end && dom(c, kb, mb) < 1 ? 0 : outside(c, kb, mb) * 3.2 * mg_pow(x, 1.5)) +
           (c.r == kb && kb != ka ? 2.5 : 0) + (c.r == ka ? 2.2 : 0) + (end ? dom(c, kb, mb) * 1.6 : 0);
}
/* the cheapest chain of triads: the voices move little, each is at home in
 * the old key first and in the new one later, the last one asks for the tonic */
static void find_path(mg_bridge *b, int key, int mode)
{
    static double s[24], t[24];
    static int8_t from[16][24];
    const int      kb = mg_mod(key, 12), n = b->m;
    const mg_triad home = { kb, minor_mode(mode) };
    int            i, j, q, w = 0;
    for (i = 0; i < 24; i++) s[i] = cost(b, all(i), 0, kb, mode) + step(b->last, all(i));
    for (j = 1; j < n; j++) {
        for (i = 0; i < 24; i++) {
            double best = 0;
            for (q = 0; q < 24; q++) { const double x = s[q] + step(all(q), all(i)); if (!q || x < best - 1e-9) { best = x; from[j][i] = (int8_t)q; } }
            t[i] = best + cost(b, all(i), j, kb, mode);
        }
        for (i = 0; i < 24; i++) s[i] = t[i];
    }
    double best = 0;
    for (q = 0; q < 24; q++) { const double x = s[q] + step(all(q), home); if (!q || x < best - 1e-9) { best = x; w = q; } }
    for (j = n - 1; j >= 0; j--) { b->path[j].t = all(w); if (j) w = from[j][w]; }
    int k = n - 1; /* from this chord on the new key is what one hears */
    while (k > 0 && !outside(b->path[k - 1].t, kb, mode) && (2 * k > n || outside(b->path[k - 1].t, b->kkey, b->kmode) > 0)) k--;
    for (j = 0; j < n; j++) { b->path[j].key = j >= k ? key : b->kkey; b->path[j].mode = j >= k ? mode : b->kmode; }
}

static void set_last(mg_bridge *b, const mg_chord *c, int key, int mode)
{
    b->last.r = mg_mod(key + c->root, 12);
    b->last.minor = mg_has(c->pcs, c->n, mg_mod(c->root + 3, 12)) || (!mg_has(c->pcs, c->n, mg_mod(c->root + 4, 12)) && minor_mode(mode));
    b->kkey = key; b->kmode = mode;
}

static double most(double a, double b) { return a > b ? a : b; }
/* for each part: when it begins to change, when it is done, and how loud it
 * is on the edge where it comes in or stops */
static void plan(mg_bridge *b, int isnew, uint32_t used)
{
    const mg_comp *c = b->c[isnew];
    const double   n = b->n, H = b->home, Q = b->q, K = most(1, mg_round((H + Q) / 2)), O = most(1, H);
    int            has = 0;
    for (int i = 0; i < c->ntr; i++) if ((c->tr[i].role == MGR_PAD || c->tr[i].role == MGR_PAD2) && (used >> i & 1)) has = 1;
#define E(x, y, v) do { e[0] = (x); e[1] = (y); e[2] = (v); } while (0)
    for (int i = 0; i < c->ntr; i++) {
        double *e = b->env[isnew][i];
        if (isnew) switch (c->tr[i].role) {
        case MGR_PAD: E(H, H + 1, .25); break;
        case MGR_PAD2: E(Q - 1, Q, .2); break;
        case MGR_BASS: E(Q, Q + 1, .5); break;
        case MGR_KIT: E(K, K + 2, .45); break;
        case MGR_ARP: if (has) E(mg_min(n - 1, Q + 1), n, .3); else E(most(H, Q - 1), Q + 1, .3); break;
        case MGR_LEAD: E(n, n + 1, .5); break;
        case MGR_AIR: E(Q, Q + 1, 0); break;
        default: E(0, H + 1, 0);
        } else switch (c->tr[i].role) {
        case MGR_PAD: E(Q - 1, n, .35); break;
        case MGR_PAD2: E(H, Q, 0); break;
        case MGR_BASS: E(Q - 1, Q, .5); break;
        case MGR_KIT: E(most(0, K - 2), K, .45); break;
        case MGR_ARP: if (has) E(0, O, 0); else E(H, Q, .4); break;
        case MGR_LEAD: case MGR_AIR: E(0, O, 0); break;
        default: E(H, Q, 0);
        }
    }
}
double mg_bridge_env(const mg_bridge *b, int isnew, int i, double u)
{
    const double *e = b->env[isnew][i], k = mg_clamp((u - e[0]) / (e[1] - e[0]), 0, 1);
    if (isnew) return u < e[0] ? 0 : mg_lerp(e[2], 1, k);
    return u >= e[1] ? 0 : mg_lerp(1, e[2], k);
}

static double lg2(double x) /* only compared with .6 */
{
    return (double)mgf_log2((float)x);
}
void mg_bridge_init(mg_bridge *b, mg_comp *from, mg_comp *to, double sec, const mg_params *p, uint32_t used, mg_comp *scratch)
{
    mg_params    q = *p;
    uint32_t     ub = 0;
    const double ta = from->bpmnow != 0 ? from->bpmnow : mg_aim(from, p), tb = mg_aim(to, p), x = lg2(tb / ta);
    b->c[0] = from; b->c[1] = to;
    b->r = x > .6 ? 2 : x < -.6 ? .5 : 1;
    b->reps[0] = b->r < 1 ? 2 : 1; b->reps[1] = b->r > 1 ? 2 : 1;
    const double unit = 240 * b->reps[0] / ta;
    b->n = (int)mg_clamp(mg_round(sec / unit), 2, 16);
    b->t0 = ta; b->t1 = ta * mg_clamp(tb / b->r / ta, mg_exp(-.09 * b->n), mg_exp(.09 * b->n));
    b->home = b->n > 3 ? 1 : 0; b->q = b->n > 3 ? b->n - 1 : b->n;
    b->per = unit > 3.2 || b->n == 2 ? 2 : 1; b->m = (b->q - b->home) * b->per;
    b->u = 0; b->havepath = 0; b->fi = 0; b->fsig[0] = 1; b->fkey = 999;
    set_last(b, &from->lastch, from->lastkey, from->lastmode);
    /* what the new piece would play with the controls where they are */
    mg_comp_init(scratch, (int)(to->style - mg_styles), to->isub, to->seed, to->opt_free, to->ev.pool, to->alt.pool);
    scratch->opt_real = to->opt_real; scratch->sec = 1;
    q.arc = 0;
    for (int i = 0; i < 8; i++) {
        mg_next(scratch, &q);
        for (int k = 0; k < scratch->ev.n; k++) if (mg_at(scratch, k)->type == MG_NOTE) ub |= 1u << mg_at(scratch, k)->tr;
    }
    plan(b, 0, used); plan(b, 1, ub);
}

static void bar(mg_bridge *b, const mg_params *p, int isnew, int i, int cnt, const mg_harm *H, mg_bridge_out out, void *ctx)
{
    mg_comp     *c = b->c[isnew];
    const double x0 = b->u + (double)i / cnt, x1 = b->u + (double)(i + 1) / cnt;
    mg_next_in(c, p, b->t0 * mg_pow(b->t1 / b->t0, mg_clamp((double)b->u / b->n, 0, 1)) * (isnew ? b->r : 1), H);
    b->pit = b->hang = 0;
    for (int t = 0; t < c->ntr; t++) {
        const double *e = b->env[isnew][t], v0 = mg_bridge_env(b, isnew, t, x0);
        const int     role = c->tr[t].role;
        b->la[t] = v0;
        b->lb[t] = isnew ? (x1 <= e[0] + 1e-6 ? 0 : mg_bridge_env(b, 1, t, x1)) : v0 == 0 ? 0 : x1 >= e[1] - 1e-6 ? e[2] : mg_bridge_env(b, 0, t, x1);
        if (role <= MGR_LEAD) b->pit |= (uint16_t)(1u << t);
        if (role == MGR_PAD || role == MGR_PAD2) b->hang |= (uint16_t)(1u << t);
    }
    int m = 0;
    for (int k = 0; k < c->ev.n; k++) {
        const int id = c->ev.ix[k];
        mg_ev    *x = &c->ev.pool[id];
        if (x->type == MG_NOTE && b->la[x->tr] == 0 && b->lb[x->tr] == 0) {
            const int role = c->tr[x->tr].role;
            /* a long sound that will come up later has to begin now */
            if (!isnew || !(role <= MGR_BASS || role == MGR_AIR)) continue;
            x->fl |= MG_HIDE;
        }
        c->ev.ix[m++] = (uint16_t)id;
    }
    c->ev.n = (uint16_t)m;
    b->ncut = c->nch;
    for (int k = 0; k < c->nch; k++) {
        b->cutt[k] = k * 4.0 / c->nch; b->cut[k] = 0;
        for (int j = 0; j < c->ch[k].n; j++) b->cut[k] |= (uint16_t)(1u << mg_mod(c->ch[k].pcs[j] + c->keyout, 12));
    }
    out(ctx, b, isnew, i, cnt);
}

static void arrive(mg_comp *c) { c->sec = 1; c->sb = 0; c->warm = 1; }

int mg_bridge_next(mg_bridge *b, const mg_params *p, mg_bridge_out out, void *ctx)
{
    static mg_harm H, G;
    const int u = b->u, lead = u < b->home ? 0 : u >= b->q ? 1 : 2;
    int       i, w;
    if (u == b->q) arrive(b->c[1]);
    if (lead == 2) {
        if (!b->havepath) { find_path(b, b->c[1]->key, mg_mode_of(b->c[1], p)); b->havepath = 1; }
        const int j = (u - b->home) * b->per, z = j + b->per - 1, key = b->path[z].key;
        H.n = b->per; H.key = key; H.mode = b->path[z].mode; H.i = 0;
        for (i = 0; i < b->per; i++) chord_in(&H.ch[i], b->path[j + i].t, key);
        H.hasnext = z + 1 < b->m;
        if (H.hasnext) chord_in(&H.next, b->path[z + 1].t, key);
        for (w = 0; w < 2; w++) for (i = 0; i < b->reps[w]; i++) {
            G = H;
            if (b->reps[w] > 1 && H.n > 1) { G.n = 1; G.ch[0] = H.ch[i]; G.hasnext = i + 1 < H.n; if (G.hasnext) G.next = H.ch[i + 1]; }
            else G.i = H.i * b->reps[w] + i;
            bar(b, p, w, i, b->reps[w], &G, out, ctx);
        }
    } else { /* one of them leads, the other takes its chords */
        mg_comp *L = b->c[lead];
        char     sig[28];
        int      k = 0;
        H.n = 0;
        for (i = 0; i < b->reps[lead]; i++) {
            bar(b, p, lead, i, b->reps[lead], 0, out, ctx);
            for (int j = 0; j < L->nch; j++) {
                int same = H.n > 0;
                for (int s = 0; same && s < 13; s++) { if (H.ch[H.n - 1].sym[s] != L->ch[j].sym[s]) same = 0; if (!L->ch[j].sym[s]) break; }
                if (!same && H.n < 2) H.ch[H.n++] = L->ch[j];
            }
        }
        for (i = 0; i < H.n; i++) { if (i) sig[k++] = ','; for (int s = 0; H.ch[i].sym[s]; s++) sig[k++] = H.ch[i].sym[s]; }
        sig[k] = 0;
        int same = b->fkey == L->keyout;
        for (i = 0; same; i++) { if (sig[i] != b->fsig[i]) same = 0; if (!sig[i]) break; }
        b->fi = same ? b->fi + 1 : 0; b->fkey = L->keyout;
        for (i = 0; i <= k; i++) b->fsig[i] = sig[i];
        H.key = L->keyout; H.mode = L->mode; H.i = b->fi; H.hasnext = 0;
        w = 1 - lead;
        for (i = 0; i < b->reps[w]; i++) {
            G = H;
            if (b->reps[w] > 1 && H.n == 2) { G.n = 1; G.ch[0] = H.ch[i]; G.i = 0; } else G.i = H.i * b->reps[w] + i;
            bar(b, p, w, i, b->reps[w], &G, out, ctx);
        }
        if (!lead) set_last(b, &H.ch[H.n - 1], H.key, H.mode);
    }
    if (++b->u < b->n) return 0;
    if (b->q >= b->n) arrive(b->c[1]);
    return 1;
}
