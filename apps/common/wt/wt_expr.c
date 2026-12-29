/* wt - formulas.  See wt_expr.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "wt_expr.h"

#include <stddef.h>

#include "wt_math.h"

enum { O_NUM, O_VAR, O_ADD, O_SUB, O_MUL, O_DIV, O_POW, O_MOD, O_NEG, O_LT, O_GT, O_LE, O_GE, O_EQ, O_NE, O_IF, O_SUM, O_FN };
enum { F_SIN, F_COS, F_TAN, F_ABS, F_SQRT, F_EXP, F_LN, F_LOG2, F_TANH, F_ATAN, F_FLOOR, F_FRAC, F_SIGN,
       F_SAW, F_TRI, F_SQR, F_PULSE, F_MIN, F_MAX, F_CLAMP, F_MIX, F_POW, F_RND, F_NOISE, F_GAUSS, F_FOLD, F_CRUSH };
static const struct { const char *name; uint8_t f, args; } k_fn[] = {
    { "sin", F_SIN, 1 }, { "cos", F_COS, 1 }, { "tan", F_TAN, 1 }, { "abs", F_ABS, 1 }, { "sqrt", F_SQRT, 1 }, { "exp", F_EXP, 1 },
    { "ln", F_LN, 1 }, { "log", F_LN, 1 }, { "log2", F_LOG2, 1 }, { "tanh", F_TANH, 1 }, { "atan", F_ATAN, 1 }, { "floor", F_FLOOR, 1 },
    { "frac", F_FRAC, 1 }, { "sign", F_SIGN, 1 },
    /* waves of a cycle that is 0..1 long, not 2 pi: saw(x), tri(2*x), pulse(x, .25) */
    { "saw", F_SAW, 1 }, { "tri", F_TRI, 1 }, { "sqr", F_SQR, 1 }, { "pulse", F_PULSE, 2 },
    { "min", F_MIN, 2 }, { "max", F_MAX, 2 }, { "clamp", F_CLAMP, 3 }, { "mix", F_MIX, 3 }, { "pow", F_POW, 2 },
    { "rnd", F_RND, 1 },     /* 0..1, always the same for the same whole number */
    { "noise", F_NOISE, 0 }, /* another one every time, -1..1 */
    { "gauss", F_GAUSS, 3 }, /* gauss(at, middle, width): a bump, for formants */
    { "fold", F_FOLD, 1 },   /* turned back at -1 and 1 as often as needed */
    { "crush", F_CRUSH, 2 }, /* crush(value, steps) */
};
#define NFN ((int)(sizeof k_fn / sizeof k_fn[0]))

/* ---- reading ------------------------------------------------------------- */

static int bad(wt_expr *e, const char *why)
{
    if (!e->error) { e->error = why; e->at = (int)(e->s - e->s0); }
    return 0;
}
static int node(wt_expr *e, int op, int a, int b)
{
    if (e->n >= WT_EXPR_NODES) return bad(e, "too long");
    wt_node *p = &e->node[e->n];
    p->op = (uint8_t)op; p->n = 0; p->a = (int16_t)a; p->b = (int16_t)b; p->c = p->d = 0; p->v = 0;
    return e->n++;
}
static void gap(wt_expr *e) { while (*e->s == ' ' || *e->s == '\t') e->s++; }
static int  take(wt_expr *e, char c) { gap(e); if (*e->s != c) return 0; e->s++; return 1; }
static int  letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int  digit(char c) { return c >= '0' && c <= '9'; }
static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static int choice(wt_expr *e);

static int number(wt_expr *e)
{
    float v = 0, k = 1;
    int   any = 0;
    while (digit(*e->s)) { v = v * 10 + (float)(*e->s++ - '0'); any = 1; }
    if (*e->s == '.') { e->s++; while (digit(*e->s)) { k *= 0.1f; v += k * (float)(*e->s++ - '0'); any = 1; } }
    if (!any) return bad(e, "a number is wanted");
    const int i = node(e, O_NUM, 0, 0);
    e->node[i].v = v;
    return i;
}
static int variable(wt_expr *e, char c)
{
    for (int i = e->nvar - 1; i >= 0; i--) if (e->name[i] == c) {
        const int k = node(e, O_VAR, i, 0);
        if (i == WT_VW) e->uses_w = 1;
        return k;
    }
    return -1;
}
static int atom(wt_expr *e)
{
    gap(e);
    if (digit(*e->s) || *e->s == '.') return number(e);
    if (take(e, '(')) {
        if (++e->depth > WT_EXPR_DEPTH) return bad(e, "too many brackets");
        const int i = choice(e);
        e->depth--;
        if (!e->error && !take(e, ')')) return bad(e, "a bracket is not closed");
        return i;
    }
    if (!letter(*e->s)) return bad(e, *e->s ? "not understood" : "something is missing at the end");
    const char *from = e->s;
    char        w[8];
    int         n = 0;
    while (letter(*e->s) || (n && digit(*e->s))) { if (n < 7) w[n++] = low(*e->s); e->s++; }
    w[n] = 0;
    if (n == 1) {
        const int i = variable(e, w[0]);
        if (i >= 0) return i;
        if (w[0] == 'e') { const int k = node(e, O_NUM, 0, 0); e->node[k].v = 2.7182818f; return k; }
    }
    if (n == 2 && w[0] == 'p' && w[1] == 'i') { const int k = node(e, O_NUM, 0, 0); e->node[k].v = 3.1415927f; return k; }
    if (n == 3 && w[0] == 's' && w[1] == 'u' && w[2] == 'm') {
        if (!take(e, '(')) return bad(e, "a bracket is wanted");
        gap(e);
        if (!letter(*e->s) || letter(e->s[1])) return bad(e, "sum(k, from, to, what)");
        const char k = low(*e->s++);
        if (e->nvar >= WT_EXPR_VARS) return bad(e, "too many sums");
        if (++e->depth > WT_EXPR_DEPTH) return bad(e, "too many brackets");
        if (!take(e, ',')) return bad(e, "a comma is wanted");
        const int a = choice(e);
        if (e->error || !take(e, ',')) return bad(e, "a comma is wanted");
        const int b = choice(e);
        if (e->error || !take(e, ',')) return bad(e, "a comma is wanted");
        const int slot = e->nvar;
        e->name[e->nvar++] = k;
        const int c = choice(e);
        e->nvar--; e->depth--;
        if (e->error || !take(e, ')')) return bad(e, "a bracket is not closed");
        const int i = node(e, O_SUM, a, b);
        e->node[i].c = (int16_t)c; e->node[i].n = (uint8_t)slot;
        return i;
    }
    for (int f = 0; f < NFN; f++) {
        int j = 0;
        while (k_fn[f].name[j] && k_fn[f].name[j] == w[j]) j++;
        if (k_fn[f].name[j] || w[j]) continue;
        int arg[3] = { 0, 0, 0 };
        if (!take(e, '(')) return bad(e, "a bracket is wanted");
        if (++e->depth > WT_EXPR_DEPTH) return bad(e, "too many brackets");
        for (int a = 0; a < k_fn[f].args; a++) {
            if (a && !take(e, ',')) return bad(e, "too few numbers for this function");
            arg[a] = choice(e);
            if (e->error) return 0;
        }
        e->depth--;
        if (!take(e, ')')) return bad(e, "a bracket is not closed");
        const int i = node(e, O_FN, arg[0], arg[1]);
        e->node[i].c = (int16_t)arg[2]; e->node[i].n = k_fn[f].f;
        return i;
    }
    e->s = from;
    return bad(e, "no such word");
}
static int unary(wt_expr *e);
static int power(wt_expr *e)
{
    const int a = atom(e);
    if (e->error || !take(e, '^')) return a;
    if (++e->depth > WT_EXPR_DEPTH) return bad(e, "too many brackets");
    const int b = unary(e); /* 2^-3^2 is 2^(-(3^2)) */
    e->depth--;
    return node(e, O_POW, a, b);
}
static int unary(wt_expr *e)
{
    int minus = 0;
    for (;;) { if (take(e, '-')) minus ^= 1; else if (!take(e, '+')) break; }
    const int a = power(e);
    return minus && !e->error ? node(e, O_NEG, a, 0) : a;
}
static int term(wt_expr *e)
{
    int a = unary(e);
    while (!e->error) {
        const int op = take(e, '*') ? O_MUL : take(e, '/') ? O_DIV : take(e, '%') ? O_MOD : -1;
        if (op < 0) break;
        const int b = unary(e);
        a = node(e, op, a, b);
    }
    return a;
}
static int total(wt_expr *e)
{
    int a = term(e);
    while (!e->error) {
        const int op = take(e, '+') ? O_ADD : take(e, '-') ? O_SUB : -1;
        if (op < 0) break;
        const int b = term(e);
        a = node(e, op, a, b);
    }
    return a;
}
static int compare(wt_expr *e)
{
    const int a = total(e);
    if (e->error) return 0;
    gap(e);
    int op = -1;
    const char c = *e->s, d = c ? e->s[1] : 0;
    if (c == '<') op = d == '=' ? O_LE : O_LT;
    else if (c == '>') op = d == '=' ? O_GE : O_GT;
    else if (c == '=') op = O_EQ;
    else if (c == '!' && d == '=') op = O_NE;
    if (op < 0) return a;
    e->s += d == '=' ? 2 : 1;
    const int b = total(e);
    return node(e, op, a, b);
}
static int choice(wt_expr *e)
{
    const int a = compare(e);
    if (e->error || !take(e, '?')) return a;
    if (++e->depth > WT_EXPR_DEPTH) return bad(e, "too many brackets");
    const int b = choice(e);
    if (e->error) return 0;
    if (!take(e, ':')) return bad(e, "a colon is wanted");
    const int c = choice(e), i = node(e, O_IF, a, b);
    e->node[i].c = (int16_t)c;
    e->depth--;
    return i;
}
static int deep(const wt_expr *e, int i) /* how deep the walk will go */
{
    const wt_node *p = &e->node[i];
    int            a = 0, b = 0, c = 0;
    if (p->op == O_NUM || p->op == O_VAR) return 1;
    int args = 2;
    if (p->op == O_NEG) args = 1;
    else if (p->op == O_IF || p->op == O_SUM) args = 3;
    else if (p->op == O_FN) { args = 0; for (int f = 0; f < NFN; f++) if (k_fn[f].f == p->n) args = k_fn[f].args; }
    if (args > 0) a = deep(e, p->a);
    if (args > 1) b = deep(e, p->b);
    if (args > 2) c = deep(e, p->c);
    if (b > a) a = b;
    return 1 + (c > a ? c : a);
}
int wt_expr_parse(wt_expr *e, const char *text)
{
    e->n = 0; e->uses_w = 0; e->error = NULL; e->at = 0; e->s = e->s0 = text; e->depth = 0; e->rnd = 0x1234567;
    e->name[WT_VX] = 'x'; e->name[WT_VT] = 't'; e->name[WT_VW] = 'w'; e->name[WT_VN] = 'n'; e->nvar = 4;
    for (int i = 0; i < WT_EXPR_VARS; i++) e->var[i] = 0;
    e->root = choice(e);
    gap(e);
    if (!e->error && *e->s) bad(e, "not understood");
    /* a chain of a hundred additions has no brackets and is as deep all the same */
    if (!e->error && deep(e, e->root) > 2 * WT_EXPR_DEPTH) bad(e, "too long: use sum()");
    return e->error == NULL;
}

/* ---- walking ------------------------------------------------------------- */

static float quot(float a, float b)
{
    if (wt_abs(b) < 1e-9f) return 0; /* sin(x)/x at 0 and the like: a hole, not a spike */
    return a * wt_rcp(b);
}
static float atan1(float x)
{
    const float a = wt_abs(x);
    const int   inv = a > 1;
    const float t = inv ? wt_rcp(a) : a, y = t * t;
    float       r = t * (0.9998660f + y * (-0.3302995f + y * (0.1801410f + y * (-0.0851330f + y * 0.0208351f))));
    if (inv) r = 1.5707963f - r;
    return x < 0 ? -r : r;
}
static float walk(wt_expr *e, int i)
{
    const wt_node *p = &e->node[i];
    float          a, b, c;
    switch (p->op) {
    case O_NUM: return p->v;
    case O_VAR: return e->var[p->a];
    case O_IF: return walk(e, p->a) > 0 ? walk(e, p->b) : walk(e, p->c);
    case O_NEG: return -walk(e, p->a);
    case O_SUM: {
        const int from = (int)wt_clamp(walk(e, p->a), -4096, 4096), to = (int)wt_clamp(walk(e, p->b), -4096, 4096);
        a = 0;
        for (int k = from; k <= to && k < from + 512; k++) { e->var[p->n] = (float)k; a += walk(e, p->c); }
        return a;
    }
    case O_FN: break;
    default:
        a = walk(e, p->a); b = walk(e, p->b);
        switch (p->op) {
        case O_ADD: return a + b;
        case O_SUB: return a - b;
        case O_MUL: return a * b;
        case O_DIV: return quot(a, b);
        case O_POW: return wt_pow(a, b);
        case O_MOD: if (wt_abs(b) < 1e-9f) return 0; c = a * wt_rcp(b); if (wt_abs(c) > 1e9f) return 0; return a - b * wt_floor(c);
        case O_LT: return a < b;
        case O_GT: return a > b;
        case O_LE: return a <= b;
        case O_GE: return a >= b;
        case O_EQ: return a == b;
        default: return a != b;
        }
    }
    if (p->n == F_NOISE) return wt_rand1(&e->rnd) * 2 - 1;
    a = walk(e, p->a);
    if (wt_abs(a) > 1e6f) a = a > 0 ? 1e6f : -1e6f;
    switch (p->n) {
    case F_SIN: return wt_sin1(a * 0.15915494f);
    case F_COS: return wt_sin1(a * 0.15915494f + 0.25f);
    case F_TAN: a *= 0.15915494f; return wt_clamp(quot(wt_sin1(a), wt_sin1(a + 0.25f)), -1e3f, 1e3f);
    case F_ABS: return wt_abs(a);
    case F_SQRT: return wt_sqrt(a);
    case F_EXP: return wt_exp2(wt_min(a * 1.4426950f, 60));
    case F_LN: return a > 1e-30f ? wt_log2(a) * 0.6931472f : -60;
    case F_LOG2: return a > 1e-30f ? wt_log2(a) : -100;
    case F_TANH: return wt_tanh(a);
    case F_ATAN: return atan1(a);
    case F_FLOOR: return wt_floor(a);
    case F_FRAC: return a - wt_floor(a);
    case F_SIGN: return a > 0 ? 1.0f : a < 0 ? -1.0f : 0;
    case F_SAW: a += 0.5f; return 2 * (a - wt_floor(a)) - 1; /* begins at 0 and rises */
    case F_TRI: a += 0.25f; a -= wt_floor(a); return a < 0.5f ? 4 * a - 1 : 3 - 4 * a;
    case F_SQR: return a - wt_floor(a) < 0.5f ? 1.0f : -1.0f;
    case F_RND: { uint32_t s = (uint32_t)(int32_t)wt_floor(a) * 2654435761u + 0x9E3779B9u; if (!s) s = 1; (void)wt_rand(&s); (void)wt_rand(&s); return wt_rand1(&s); }
    case F_FOLD: a = (a + 1) * 0.25f; a -= wt_floor(a); return a < 0.5f ? 4 * a - 1 : 3 - 4 * a;
    default: break;
    }
    b = walk(e, p->b);
    switch (p->n) {
    case F_PULSE: return a - wt_floor(a) < b ? 1.0f : -1.0f;
    case F_MIN: return wt_min(a, b);
    case F_MAX: return wt_max(a, b);
    case F_POW: return wt_pow(a, b);
    case F_CRUSH: b = wt_clamp(b, 1, 1e4f); return wt_floor(a * b + 0.5f) * wt_rcp(b);
    default: break;
    }
    c = walk(e, p->c);
    switch (p->n) {
    case F_CLAMP: return wt_clamp(a, b, c);
    case F_MIX: return a + (b - a) * c;
    default: a = quot(a - b, c); return wt_exp2(-0.7213475f * wt_min(a * a, 200)); /* F_GAUSS */
    }
}
float wt_expr_eval(wt_expr *e)
{
    wt_bits r = { walk(e, e->root) };
    if ((r.u & 0x7F800000u) == 0x7F800000u) return 0; /* infinite, or not a number */
    return wt_clamp(r.f, -1e6f, 1e6f);
}
static uint32_t cost(const wt_expr *e, int i)
{
    const wt_node *p = &e->node[i];
    switch (p->op) {
    case O_NUM: case O_VAR: return 1;
    case O_NEG: return 1 + cost(e, p->a);
    case O_IF: return 1 + cost(e, p->a) + cost(e, p->b) + cost(e, p->c);
    case O_SUM: {
        const wt_node *a = &e->node[p->a], *b = &e->node[p->b];
        uint32_t       k = 512; /* its ends are not plain numbers: the most there can be */
        if (a->op == O_NUM && b->op == O_NUM) k = b->v < a->v ? 0 : (uint32_t)wt_min(b->v - a->v + 1, 512);
        return 2 + k * (1 + cost(e, p->c));
    }
    case O_FN: {
        uint32_t c = 3;
        for (int f = 0; f < NFN; f++) if (k_fn[f].f == p->n) {
            if (k_fn[f].args > 0) c += cost(e, p->a);
            if (k_fn[f].args > 1) c += cost(e, p->b);
            if (k_fn[f].args > 2) c += cost(e, p->c);
            break;
        }
        return c;
    }
    default: return 1 + cost(e, p->a) + cost(e, p->b);
    }
}
uint32_t wt_expr_cost(const wt_expr *e) { return cost(e, e->root); }
