/*
 * ArgonOS browser - CSS: stylesheet parser, selector matching, cascade.
 *
 * The panel is dense (about 286 ppi), so one CSS pixel is DPR = 1.375 device
 * pixels: a site's 16px text is 22 px on the glass, and media queries see a
 * viewport of 640 / 1.375 = 465 CSS pixels - a phone, which is what most
 * sites lay out best for a screen this size.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "css.h"
#include "br.h"

#include <stdlib.h>
#include <string.h>

#define DPR_NUM 11
#define DPR_DEN 8 /* 1.375 */
#define BASE_FONT 22 /* device px of 16 CSS px */

/* ---- property ids -------------------------------------------------------- */

#define PROPS(X)                                                             \
    X(display) X(color) X(background) X(background_color) X(font_size)       \
    X(font_weight) X(font_style) X(font_family) X(font) X(text_decoration)   \
    X(text_decoration_line) X(white_space) X(text_align) X(list_style)       \
    X(list_style_type) X(visibility) X(position) X(float) X(margin)          \
    X(margin_top) X(margin_right) X(margin_bottom) X(margin_left)            \
    X(margin_inline) X(margin_block) X(padding) X(padding_top)               \
    X(padding_right) X(padding_bottom) X(padding_left) X(padding_inline)     \
    X(padding_block) X(width) X(max_width) X(min_width) X(height)            \
    X(max_height) X(border) X(border_width) X(border_color) X(border_top)    \
    X(border_bottom) X(border_left) X(border_right) X(line_height)           \
    X(flex_direction) X(flex_flow) X(flex_wrap) X(flex) X(flex_grow)         \
    X(flex_basis) X(order) X(grid_template_columns) X(text_transform)        \
    X(clip) X(clip_path) X(overflow) X(left) X(top) X(opacity)               \
    X(inset) X(content_visibility)

typedef enum {
    P_NONE = 0,
#define X(n) P_##n,
    PROPS(X)
#undef X
    P__COUNT
} prop_t;

static const char *const k_props[] = {
    "",
#define X(n) #n,
    PROPS(X)
#undef X
};

static int prop_lookup(const char *s, size_t n)
{
    char buf[32];
    if (n >= sizeof buf) return P_NONE;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        buf[i] = (c == '-') ? '_' : c;
    }
    buf[n] = 0;
    for (int i = 1; i < P__COUNT; i++) {
        if (strcmp(k_props[i], buf) == 0) return i;
    }
    return P_NONE;
}

/* ---- selectors ----------------------------------------------------------- */

enum { SS_TAG, SS_ID, SS_CLASS, SS_ATTR, SS_PSEUDO, SS_NOT, SS_NEVER, SS_ANY };
enum { AT_EXISTS, AT_EQ, AT_WORD, AT_PREFIX, AT_SUFFIX, AT_SUBSTR, AT_DASH };
enum { PS_FIRST, PS_LAST, PS_ROOT, PS_ONLY, PS_EMPTY, PS_LINK };
enum { CB_NONE, CB_DESC, CB_CHILD, CB_ADJ, CB_SIB };

typedef struct simple {
    struct simple *next;
    uint8_t kind, op;
    uint16_t tag;
    const char *name;   /* id, class, attribute name; tag name if unknown */
    const char *value;
    struct simple *inner; /* :not(...) */
} simple_t;

typedef struct compound {
    struct compound *prev; /* to the left */
    uint8_t comb;          /* how this one relates to `prev` */
    simple_t *simples;
} compound_t;

typedef struct decl {
    uint8_t prop, important;
    const char *value;
} decl_t;

typedef struct rule {
    compound_t *sel;       /* rightmost compound */
    uint32_t spec;
    uint32_t order;
    decl_t *decls;
    int ndecls;
    /* index key: rightmost id/class/tag (0 = universal) */
    uint8_t key_kind;
    const char *key;
    uint16_t key_tag;
    /* keys some ancestor must have (bloom-filter prefilter) */
    uint32_t anc[4];
    uint8_t nanc;
} rule_t;

struct css_sheet {
    struct css_sheet *next;
    rule_t *rules;
    int n, cap;
};

/* ---- small parsing helpers ----------------------------------------------- */

typedef struct {
    const char *p, *end;
    arena_t *a;
    css_ctx_t *c;
    uint32_t order;
} parser_t;

static int is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static int is_ident(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || (unsigned char)c >= 0x80 || c == '\\';
}

static void skip_ws(parser_t *ps)
{
    for (;;) {
        while (ps->p < ps->end && is_ws(*ps->p)) ps->p++;
        if (ps->p + 1 < ps->end && ps->p[0] == '/' && ps->p[1] == '*') {
            const char *e = ps->p + 2;
            while (e + 1 < ps->end && !(e[0] == '*' && e[1] == '/')) e++;
            ps->p = e + 2 <= ps->end ? e + 2 : ps->end;
            continue;
        }
        break;
    }
}

/* Skip a balanced block starting at '{' (or the rest of a statement). */
static void skip_block(parser_t *ps)
{
    int depth = 0;
    while (ps->p < ps->end) {
        char c = *ps->p++;
        if (c == '"' || c == '\'') {
            while (ps->p < ps->end && *ps->p != c) {
                if (*ps->p == '\\') ps->p++;
                ps->p++;
            }
            ps->p++;
        } else if (c == '{') {
            depth++;
        } else if (c == '}') {
            if (--depth <= 0) return;
        } else if (c == ';' && depth == 0) {
            return;
        }
    }
}

static char *lower_dup(arena_t *a, const char *s, size_t n)
{
    char *d = (char *)arena_alloc(a, n + 1);
    if (!d) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\\' && i + 1 < n) { c = s[++i]; }
        d[j++] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    d[j] = 0;
    return d;
}

static char *keep_dup(arena_t *a, const char *s, size_t n)
{
    char *d = (char *)arena_alloc(a, n + 1);
    if (!d) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\\' && i + 1 < n) c = s[++i];
        d[j++] = c;
    }
    d[j] = 0;
    return d;
}

/* ---- selector parsing ---------------------------------------------------- */

static simple_t *new_simple(parser_t *ps, int kind)
{
    simple_t *s = (simple_t *)arena_alloc(ps->a, sizeof(simple_t));
    if (s) memset(s, 0, sizeof *s), s->kind = (uint8_t)kind;
    return s;
}

static const char *ident_end(const char *p, const char *end)
{
    while (p < end && is_ident(*p)) {
        if (*p == '\\' && p + 1 < end) p++;
        p++;
    }
    return p;
}

static simple_t *parse_simple(parser_t *ps, const char *end, uint32_t *spec);

/* One compound: simples until a combinator, comma or the end. */
static compound_t *parse_compound(parser_t *ps, const char *end, uint32_t *spec)
{
    compound_t *c = (compound_t *)arena_alloc(ps->a, sizeof(compound_t));
    if (!c) return NULL;
    memset(c, 0, sizeof *c);
    simple_t **tail = &c->simples;
    int any = 0;
    while (ps->p < end) {
        char ch = *ps->p;
        if (is_ws(ch) || ch == '>' || ch == '+' || ch == '~' || ch == ',') break;
        simple_t *s = parse_simple(ps, end, spec);
        if (s == NULL) return NULL;
        *tail = s;
        tail = &s->next;
        any = 1;
    }
    return any ? c : NULL;
}

static simple_t *parse_simple(parser_t *ps, const char *end, uint32_t *spec)
{
    const char *p = ps->p;
    simple_t *s;
    if (*p == '*') {
        ps->p++;
        return new_simple(ps, SS_ANY);
    }
    if (*p == '#' || *p == '.') {
        const char *e = ident_end(p + 1, end);
        if (e == p + 1) return NULL;
        s = new_simple(ps, *p == '#' ? SS_ID : SS_CLASS);
        if (!s) return NULL;
        s->name = keep_dup(ps->a, p + 1, (size_t)(e - p - 1));
        *spec += (*p == '#') ? 0x10000 : 0x100;
        ps->p = e;
        return s;
    }
    if (*p == '[') {
        const char *e = memchr(p, ']', (size_t)(end - p));
        if (!e) return NULL;
        s = new_simple(ps, SS_ATTR);
        if (!s) return NULL;
        const char *q = p + 1;
        while (q < e && is_ws(*q)) q++;
        const char *ne = ident_end(q, e);
        s->name = lower_dup(ps->a, q, (size_t)(ne - q));
        q = ne;
        while (q < e && is_ws(*q)) q++;
        s->op = AT_EXISTS;
        if (q < e) {
            char o = *q;
            if (o == '=') { s->op = AT_EQ; q++; }
            else if (q + 1 < e && q[1] == '=') {
                s->op = o == '~' ? AT_WORD : o == '^' ? AT_PREFIX : o == '$' ? AT_SUFFIX
                      : o == '*' ? AT_SUBSTR : o == '|' ? AT_DASH : AT_EQ;
                q += 2;
            }
            while (q < e && is_ws(*q)) q++;
            const char *vs = q, *ve;
            if (q < e && (*q == '"' || *q == '\'')) {
                char qu = *q++;
                vs = q;
                while (q < e && *q != qu) q++;
                ve = q;
            } else {
                while (q < e && !is_ws(*q)) q++;
                ve = q;
                /* strip a trailing " i" flag */
            }
            s->value = keep_dup(ps->a, vs, (size_t)(ve - vs));
        }
        *spec += 0x100;
        ps->p = e + 1;
        return s;
    }
    if (*p == ':') {
        int element = (p + 1 < end && p[1] == ':');
        const char *q = p + 1 + element;
        const char *e = ident_end(q, end);
        size_t n = (size_t)(e - q);
        const char *args = NULL, *args_end = NULL;
        if (e < end && *e == '(') {
            int depth = 1;
            args = e + 1;
            const char *r = args;
            while (r < end && depth) {
                if (*r == '(') depth++;
                else if (*r == ')') depth--;
                r++;
            }
            args_end = r - 1;
            e = r;
        }
        ps->p = e;
        s = new_simple(ps, SS_PSEUDO);
        if (!s) return NULL;
        *spec += 0x100;
#define IS(lit) (n == sizeof(lit) - 1 && memcmp(q, lit, n) == 0)
        if (element || IS("before") || IS("after") || IS("first-line") ||
            IS("first-letter") || IS("placeholder") || IS("selection") || IS("marker")) {
            s->kind = SS_NEVER; /* pseudo-elements: content we do not generate */
        } else if (IS("first-child") || IS("first-of-type")) s->op = PS_FIRST;
        else if (IS("last-child") || IS("last-of-type")) s->op = PS_LAST;
        else if (IS("only-child") || IS("only-of-type")) s->op = PS_ONLY;
        else if (IS("root")) s->op = PS_ROOT;
        else if (IS("empty")) s->op = PS_EMPTY;
        else if (IS("link") || IS("any-link")) s->op = PS_LINK;
        else if (IS("not") && args) {
            parser_t sub = *ps;
            sub.p = args;
            uint32_t dummy = 0;
            while (sub.p < args_end && is_ws(*sub.p)) sub.p++;
            simple_t *in = sub.p < args_end ? parse_simple(&sub, args_end, &dummy) : NULL;
            /* :not(a, b) and :not(complex): treat as matching (safe side) */
            while (sub.p < args_end && is_ws(*sub.p)) sub.p++;
            if (in && sub.p >= args_end) {
                s->kind = SS_NOT;
                s->inner = in;
            } else {
                s->kind = SS_ANY;
            }
        } else if (IS("is") || IS("where") || IS("matches")) {
            s->kind = SS_ANY; /* approximate: matches */
        } else if (IS("nth-child") || IS("nth-of-type") || IS("nth-last-child")) {
            s->kind = SS_ANY;
        } else if (IS("visited") || IS("hover") || IS("focus") || IS("active") ||
                   IS("focus-within") || IS("focus-visible") || IS("checked") ||
                   IS("target") || IS("disabled") || IS("invalid") || IS("has") ||
                   IS("fullscreen") || IS("modal") || IS("open") || IS("popover-open") ||
                   IS("indeterminate") || IS("placeholder-shown") || IS("autofill") ||
                   IS("-webkit-autofill") || IS("host") || IS("defined") == 0) {
            /* states a page at rest is not in; and anything unknown */
            if (IS("defined") || IS("enabled") || IS("required") || IS("optional") ||
                IS("lang") || IS("dir") || IS("scope")) s->kind = SS_ANY;
            else s->kind = SS_NEVER;
        }
#undef IS
        return s;
    }
    if (is_ident(*p)) {
        const char *e = ident_end(p, end);
        s = new_simple(ps, SS_TAG);
        if (!s) return NULL;
        char *nm = lower_dup(ps->a, p, (size_t)(e - p));
        s->tag = (uint16_t)tag_lookup(nm, strlen(nm));
        s->name = nm;
        *spec += 1;
        ps->p = e;
        return s;
    }
    return NULL;
}

/* A full selector list up to `end`; adds one rule per selector. */
static int parse_selectors(parser_t *ps, const char *end, compound_t **out,
                           uint32_t *specs, int max)
{
    int n = 0;
    while (ps->p < end && n < max) {
        while (ps->p < end && is_ws(*ps->p)) ps->p++;
        compound_t *right = NULL;
        uint32_t spec = 0;
        int comb = CB_NONE, bad = 0;
        while (ps->p < end && *ps->p != ',') {
            compound_t *c = parse_compound(ps, end, &spec);
            if (c == NULL) { bad = 1; break; }
            c->prev = right;
            c->comb = (uint8_t)(right ? comb : CB_NONE);
            right = c;
            /* combinator */
            int saw_ws = 0;
            while (ps->p < end && is_ws(*ps->p)) { ps->p++; saw_ws = 1; }
            if (ps->p < end && (*ps->p == '>' || *ps->p == '+' || *ps->p == '~')) {
                comb = *ps->p == '>' ? CB_CHILD : *ps->p == '+' ? CB_ADJ : CB_SIB;
                ps->p++;
                while (ps->p < end && is_ws(*ps->p)) ps->p++;
            } else if (saw_ws) {
                comb = CB_DESC;
            }
        }
        if (bad) {
            /* skip to the next comma */
            while (ps->p < end && *ps->p != ',') ps->p++;
        } else if (right) {
            out[n] = right;
            specs[n] = spec;
            n++;
        }
        if (ps->p < end && *ps->p == ',') ps->p++;
    }
    return n;
}

/* ---- declarations -------------------------------------------------------- */

static int parse_decls(parser_t *ps, const char *end, decl_t *out, int max)
{
    int n = 0;
    while (ps->p < end) {
        skip_ws(ps);
        const char *ns = ps->p;
        while (ps->p < end && *ps->p != ':' && *ps->p != ';') ps->p++;
        if (ps->p >= end || *ps->p == ';') { ps->p++; continue; }
        const char *ne = ps->p;
        while (ne > ns && is_ws(ne[-1])) ne--;
        ps->p++;
        const char *vs = ps->p;
        int depth = 0;
        while (ps->p < end && (depth || *ps->p != ';')) {
            if (*ps->p == '(') depth++;
            else if (*ps->p == ')') depth--;
            else if (*ps->p == '"' || *ps->p == '\'') {
                char q = *ps->p++;
                while (ps->p < end && *ps->p != q) ps->p++;
            }
            ps->p++;
        }
        const char *ve = ps->p;
        if (ps->p < end) ps->p++;
        int prop = prop_lookup(ns, (size_t)(ne - ns));
        if (prop == P_NONE || n >= max) continue;
        while (vs < ve && is_ws(*vs)) vs++;
        while (ve > vs && is_ws(ve[-1])) ve--;
        int imp = 0;
        if (ve - vs >= 10) {
            const char *bang = ve - 10;
            if (memcmp(bang, "!important", 10) == 0) {
                imp = 1;
                ve = bang;
                while (ve > vs && is_ws(ve[-1])) ve--;
            }
        }
        out[n].prop = (uint8_t)prop;
        out[n].important = (uint8_t)imp;
        out[n].value = lower_dup(ps->a, vs, (size_t)(ve - vs));
        if (out[n].value) n++;
    }
    return n;
}

/* ---- media queries ------------------------------------------------------- */

/* Evaluate a media query list for our viewport (CSS px).  Unknown features
 * count as matching; print never does. */
static int media_matches(css_ctx_t *c, const char *s, size_t n)
{
    char q[256];
    if (n >= sizeof q) n = sizeof q - 1;
    for (size_t i = 0; i < n; i++) q[i] = (char)((s[i] >= 'A' && s[i] <= 'Z') ? s[i] + 32 : s[i]);
    q[n] = 0;
    int vw = c->viewport_w * DPR_DEN / DPR_NUM;
    int vh = c->viewport_h * DPR_DEN / DPR_NUM;
    /* a comma list: any part */
    char *part = q;
    for (;;) {
        char *comma = strchr(part, ',');
        if (comma) *comma = 0;
        int ok = 1, neg = 0;
        char *t = part;
        while (is_ws(*t)) t++;
        if (strncmp(t, "not ", 4) == 0) { neg = 1; t += 4; }
        if (strncmp(t, "only ", 5) == 0) t += 5;
        if (strstr(t, "print") || strstr(t, "speech")) ok = 0;
        for (char *f = strchr(t, '('); f && ok; f = strchr(f + 1, '(')) {
            char *colon = strchr(f, ':');
            char *close = strchr(f, ')');
            if (!close) break;
            if (colon && colon < close) {
                const char *name = f + 1;
                while (is_ws(*name)) name++;
                int v = atoi(colon + 1);
                const char *unit = colon + 1;
                while (*unit == ' ' || (*unit >= '0' && *unit <= '9') || *unit == '.') unit++;
                if (strncmp(unit, "em", 2) == 0 || strncmp(unit, "rem", 3) == 0) v *= 16;
                if (strncmp(name, "min-width", 9) == 0) ok = vw >= v;
                else if (strncmp(name, "max-width", 9) == 0) ok = vw <= v;
                else if (strncmp(name, "min-height", 10) == 0) ok = vh >= v;
                else if (strncmp(name, "max-height", 10) == 0) ok = vh <= v;
                else if (strncmp(name, "prefers-color-scheme", 20) == 0) ok = strstr(colon, "light") != NULL;
                else if (strncmp(name, "orientation", 11) == 0) ok = strstr(colon, "landscape") != NULL;
                else if (strncmp(name, "hover", 5) == 0) ok = strstr(colon, "none") != NULL;
                else if (strncmp(name, "pointer", 7) == 0) ok = strstr(colon, "coarse") != NULL;
                else if (strncmp(name, "prefers-reduced-motion", 22) == 0) ok = strstr(colon, "reduce") != NULL;
                else if (strncmp(name, "-webkit-min-device-pixel-ratio", 30) == 0 ||
                         strncmp(name, "min-resolution", 14) == 0) ok = v <= 1;
            }
        }
        if (neg) ok = !ok;
        if (ok) return 1;
        if (!comma) return 0;
        part = comma + 1;
    }
}

/* ---- sheet parsing ------------------------------------------------------- */

static int add_rule(css_sheet_t *sh, rule_t *r)
{
    if (sh->n == sh->cap) {
        int ncap = sh->cap ? sh->cap * 2 : 256;
        rule_t *nr = (rule_t *)br_realloc(sh->rules, (size_t)ncap * sizeof(rule_t));
        if (!nr) return -1;
        sh->rules = nr;
        sh->cap = ncap;
    }
    sh->rules[sh->n++] = *r;
    return 0;
}

static uint32_t key_hash(int kind, const char *s, size_t n)
{
    uint32_t h = 2166136261u ^ (uint32_t)(kind * 0x9E3779B1u);
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h ? h : 1;
}

/* For a selector "A B > C", the keys of A and B: some ancestor of the
 * subject must have each.  Only through descendant and child combinators. */
static void ancestor_keys(rule_t *r)
{
    r->nanc = 0;
    for (const compound_t *c = r->sel; c->prev && r->nanc < 4; c = c->prev) {
        if (c->comb != CB_DESC && c->comb != CB_CHILD) break;
        const simple_t *best = NULL;
        for (const simple_t *s = c->prev->simples; s; s = s->next) {
            if (s->kind == SS_ID) { best = s; break; }
            if (s->kind == SS_CLASS && (!best || best->kind != SS_CLASS)) best = s;
            if (s->kind == SS_TAG && !best) best = s;
        }
        if (best && best->name) r->anc[r->nanc++] = key_hash(best->kind, best->name, strlen(best->name));
    }
}

static void index_rule(rule_t *r)
{
    ancestor_keys(r);
    r->key_kind = SS_ANY;
    for (simple_t *s = r->sel->simples; s; s = s->next) {
        if (s->kind == SS_ID) { r->key_kind = SS_ID; r->key = s->name; return; }
    }
    for (simple_t *s = r->sel->simples; s; s = s->next) {
        if (s->kind == SS_CLASS) { r->key_kind = SS_CLASS; r->key = s->name; return; }
    }
    for (simple_t *s = r->sel->simples; s; s = s->next) {
        if (s->kind == SS_TAG) { r->key_kind = SS_TAG; r->key_tag = s->tag; r->key = s->name; return; }
    }
}

static void parse_rules(parser_t *ps, css_sheet_t *sh, const char *end, int depth)
{
    compound_t *sels[64];
    uint32_t specs[64];
    decl_t decls[96];
    while (ps->p < end) {
        skip_ws(ps);
        if (ps->p >= end) break;
        if (*ps->p == '}') { ps->p++; continue; }
        if (*ps->p == '@') {
            const char *kw = ps->p + 1;
            const char *ke = ident_end(kw, end);
            size_t kl = (size_t)(ke - kw);
            const char *brace = ke;
            while (brace < end && *brace != '{' && *brace != ';') brace++;
            int is_media = (kl == 5 && memcmp(kw, "media", 5) == 0);
            int is_supports = (kl == 8 && memcmp(kw, "supports", 8) == 0);
            int is_layer = (kl == 5 && memcmp(kw, "layer", 5) == 0);
            int is_container = (kl == 9 && memcmp(kw, "container", 9) == 0);
            if (brace < end && *brace == '{' && depth < 4 &&
                (is_supports || is_layer || is_container ||
                 (is_media && media_matches(ps->c, ke, (size_t)(brace - ke))))) {
                /* nested rules: find the matching close brace */
                const char *inner = brace + 1, *q = inner;
                int d = 1;
                while (q < end && d) {
                    if (*q == '{') d++;
                    else if (*q == '}') d--;
                    else if (*q == '"' || *q == '\'') {
                        char qu = *q++;
                        while (q < end && *q != qu) q++;
                    }
                    q++;
                }
                const char *close = q - 1;
                ps->p = inner;
                parse_rules(ps, sh, close, depth + 1);
                ps->p = q;
            } else {
                ps->p = brace;
                if (ps->p < end && *ps->p == '{') skip_block(ps);
                else if (ps->p < end) ps->p++;
            }
            continue;
        }
        const char *brace = ps->p;
        while (brace < end && *brace != '{') brace++;
        if (brace >= end) break;
        int ns = parse_selectors(ps, brace, sels, specs, 64);
        ps->p = brace + 1;
        const char *close = ps->p;
        while (close < end && *close != '}') {
            if (*close == '"' || *close == '\'') {
                char qu = *close++;
                while (close < end && *close != qu) close++;
            }
            close++;
        }
        int nd = parse_decls(ps, close, decls, 96);
        ps->p = close < end ? close + 1 : end;
        if (ns == 0 || nd == 0) continue;
        decl_t *keep = (decl_t *)arena_alloc(ps->a, (size_t)nd * sizeof(decl_t));
        if (!keep) return;
        memcpy(keep, decls, (size_t)nd * sizeof(decl_t));
        for (int i = 0; i < ns; i++) {
            rule_t r;
            memset(&r, 0, sizeof r);
            r.sel = sels[i];
            r.spec = specs[i];
            r.order = ps->order++;
            r.decls = keep;
            r.ndecls = nd;
            int never = 0;
            for (simple_t *s = r.sel->simples; s; s = s->next) {
                if (s->kind == SS_NEVER) never = 1;
            }
            if (never) continue;
            index_rule(&r);
            if (add_rule(sh, &r)) return;
            ps->c->rules++;
        }
    }
}

void css_init(css_ctx_t *c, int vw, int vh)
{
    memset(c, 0, sizeof *c);
    c->viewport_w = vw;
    c->viewport_h = vh;
}

int css_add_sheet(css_ctx_t *c, arena_t *a, const char *text, size_t len)
{
    css_sheet_t *sh = (css_sheet_t *)arena_alloc(a, sizeof(css_sheet_t));
    if (!sh) return -1;
    memset(sh, 0, sizeof *sh);
    static uint32_t s_order;
    parser_t ps = {text, text + len, a, c, s_order};
    parse_rules(&ps, sh, text + len, 0);
    s_order = ps.order;
    /* append, keeping document order */
    css_sheet_t **tail = &c->sheets;
    while (*tail) tail = &(*tail)->next;
    *tail = sh;
    c->sheets_n++;
    return 0;
}

void css_free(css_ctx_t *c)
{
    for (css_sheet_t *s = c->sheets; s; s = s->next) {
        br_free(s->rules);
        s->rules = NULL;
    }
    c->sheets = NULL;
}

/* ---- matching ------------------------------------------------------------ */

static int has_class(const node_t *n, const char *cls)
{
    const char *v = node_attr(n, "class");
    if (!v) return 0;
    size_t cl = strlen(cls);
    for (const char *p = v; *p;) {
        while (*p && is_ws(*p)) p++;
        const char *s = p;
        while (*p && !is_ws(*p)) p++;
        if ((size_t)(p - s) == cl && memcmp(s, cls, cl) == 0) return 1;
    }
    return 0;
}

static const node_t *prev_elem(const node_t *n)
{
    for (n = n->prev; n; n = n->prev) if (n->type == N_ELEM) return n;
    return NULL;
}

static const node_t *next_elem(const node_t *n)
{
    for (n = n->next; n; n = n->next) if (n->type == N_ELEM) return n;
    return NULL;
}

static int match_simple(const simple_t *s, const node_t *n)
{
    switch (s->kind) {
    case SS_ANY: return 1;
    case SS_NEVER: return 0;
    case SS_TAG:
        return s->tag ? n->tag == s->tag : (n->name && strcmp(n->name, s->name) == 0);
    case SS_ID: {
        const char *id = node_attr(n, "id");
        return id && strcmp(id, s->name) == 0;
    }
    case SS_CLASS: return has_class(n, s->name);
    case SS_ATTR: {
        const char *v = node_attr(n, s->name);
        if (!v) return 0;
        if (s->op == AT_EXISTS || !s->value) return 1;
        size_t vl = strlen(v), sl = strlen(s->value);
        switch (s->op) {
        case AT_EQ: return strcmp(v, s->value) == 0;
        case AT_PREFIX: return vl >= sl && memcmp(v, s->value, sl) == 0;
        case AT_SUFFIX: return vl >= sl && memcmp(v + vl - sl, s->value, sl) == 0;
        case AT_SUBSTR: return strstr(v, s->value) != NULL;
        case AT_DASH: return strcmp(v, s->value) == 0 ||
                             (vl > sl && memcmp(v, s->value, sl) == 0 && v[sl] == '-');
        case AT_WORD: {
            for (const char *p = v; *p;) {
                while (*p && is_ws(*p)) p++;
                const char *st = p;
                while (*p && !is_ws(*p)) p++;
                if ((size_t)(p - st) == sl && memcmp(st, s->value, sl) == 0) return 1;
            }
            return 0;
        }
        }
        return 0;
    }
    case SS_PSEUDO:
        switch (s->op) {
        case PS_FIRST: return prev_elem(n) == NULL;
        case PS_LAST: return next_elem(n) == NULL;
        case PS_ONLY: return prev_elem(n) == NULL && next_elem(n) == NULL;
        case PS_ROOT: return n->tag == T_html;
        case PS_EMPTY: return n->first == NULL;
        case PS_LINK: return n->tag == T_a && node_attr(n, "href") != NULL;
        }
        return 0;
    case SS_NOT:
        return !match_simple(s->inner, n);
    }
    return 0;
}

static int match_compound(const compound_t *c, const node_t *n)
{
    for (const simple_t *s = c->simples; s; s = s->next) {
        if (!match_simple(s, n)) return 0;
    }
    return 1;
}

static int match_sel(const compound_t *c, const node_t *n)
{
    if (!match_compound(c, n)) return 0;
    if (!c->prev) return 1;
    switch (c->comb) {
    case CB_CHILD:
        return n->parent && n->parent->type == N_ELEM && match_sel(c->prev, n->parent);
    case CB_DESC:
        for (const node_t *a = n->parent; a && a->type == N_ELEM; a = a->parent) {
            if (match_sel(c->prev, a)) return 1;
        }
        return 0;
    case CB_ADJ: {
        const node_t *p = prev_elem(n);
        return p && match_sel(c->prev, p);
    }
    case CB_SIB:
        for (const node_t *p = prev_elem(n); p; p = prev_elem(p)) {
            if (match_sel(c->prev, p)) return 1;
        }
        return 0;
    }
    return 0;
}

/* ---- values -------------------------------------------------------------- */

int len_px(len_t l, int container, int if_auto)
{
    if (!l.set || l.v == LEN_AUTO) return if_auto;
    if (l.pct) return (int)((long)container * l.v / 1000);
    return l.v;
}

static int to_device(double css_px) { return (int)(css_px * DPR_NUM / DPR_DEN + (css_px >= 0 ? 0.5 : -0.5)); }

/* Parse a length: px em rem % vw vh pt; returns 1 if understood. */
static int parse_len(const char *v, len_t *out, int font_px, int allow_auto)
{
    while (is_ws(*v)) v++;
    if (allow_auto && (strncmp(v, "auto", 4) == 0 || strncmp(v, "none", 4) == 0 ||
                       strncmp(v, "fit-content", 11) == 0 || strncmp(v, "max-content", 11) == 0 ||
                       strncmp(v, "min-content", 11) == 0)) {
        out->v = LEN_AUTO;
        out->pct = 0;
        out->set = 1;
        return 1;
    }
    if (strncmp(v, "calc(", 5) == 0 || strncmp(v, "min(", 4) == 0 || strncmp(v, "max(", 4) == 0 ||
        strncmp(v, "clamp(", 6) == 0 || strncmp(v, "var(", 4) == 0) {
        /* take the first number inside as an approximation */
        const char *q = strchr(v, '(') + 1;
        while (*q && !((*q >= '0' && *q <= '9') || *q == '.' || *q == '-')) {
            if (*q == '(' ) { q++; continue; }
            q++;
        }
        if (strncmp(v, "var(", 4) == 0) return 0;
        v = q;
    }
    char *e;
    double x = strtod(v, &e);
    if (e == v) return 0;
    out->pct = 0;
    out->set = 1;
    if (*e == '%') { out->v = (int16_t)(x * 10); out->pct = 1; return 1; }
    if (strncmp(e, "px", 2) == 0 || *e == 0 || is_ws(*e) || *e == ',') {
        double d = to_device(x);
        out->v = (int16_t)(d > 30000 ? 30000 : d < -30000 ? -30000 : d);
        return 1;
    }
    if (strncmp(e, "rem", 3) == 0) { out->v = (int16_t)(x * BASE_FONT); return 1; }
    if (strncmp(e, "em", 2) == 0 || strncmp(e, "ch", 2) == 0 || strncmp(e, "ex", 2) == 0) {
        out->v = (int16_t)(x * font_px * (e[0] == 'e' && e[1] == 'm' ? 1.0 : 0.5));
        return 1;
    }
    if (strncmp(e, "vw", 2) == 0) { out->v = (int16_t)(x * 10); out->pct = 1; return 1; }
    if (strncmp(e, "vh", 2) == 0) { out->v = (int16_t)(x * 480 / 100); return 1; }
    if (strncmp(e, "pt", 2) == 0) { out->v = (int16_t)to_device(x * 4 / 3); return 1; }
    out->set = 0;
    return 0;
}

static const struct { const char *n; uint32_t c; } k_colors[] = {
    {"black", 0x000000}, {"white", 0xFFFFFF}, {"red", 0xFF0000}, {"green", 0x008000},
    {"blue", 0x0000FF}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xC0C0C0},
    {"maroon", 0x800000}, {"navy", 0x000080}, {"purple", 0x800080}, {"teal", 0x008080},
    {"olive", 0x808000}, {"orange", 0xFFA500}, {"yellow", 0xFFFF00}, {"lime", 0x00FF00},
    {"aqua", 0x00FFFF}, {"fuchsia", 0xFF00FF}, {"darkgray", 0xA9A9A9}, {"darkgrey", 0xA9A9A9},
    {"lightgray", 0xD3D3D3}, {"lightgrey", 0xD3D3D3}, {"dimgray", 0x696969}, {"whitesmoke", 0xF5F5F5},
    {"gainsboro", 0xDCDCDC}, {"darkblue", 0x00008B}, {"darkred", 0x8B0000}, {"darkgreen", 0x006400},
    {"steelblue", 0x4682B4}, {"royalblue", 0x4169E1}, {"crimson", 0xDC143C}, {"tomato", 0xFF6347},
    {"gold", 0xFFD700}, {"beige", 0xF5F5DC}, {"ivory", 0xFFFFF0}, {"linen", 0xFAF0E6},
    {"aliceblue", 0xF0F8FF}, {"ghostwhite", 0xF8F8FF}, {"snow", 0xFFFAFA}, {"slategray", 0x708090},
};

static int hexv(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* Parse a colour; *alpha gets 0..255.  Returns 1 if understood. */
static int parse_color(const char *v, uint32_t *out, int *alpha)
{
    while (is_ws(*v)) v++;
    *alpha = 255;
    if (*v == '#') {
        int d[8], n = 0;
        for (const char *p = v + 1; n < 8 && hexv(*p) >= 0; p++) d[n++] = hexv(*p);
        if (n == 3 || n == 4) {
            *out = (uint32_t)((d[0] * 17) << 16 | (d[1] * 17) << 8 | (d[2] * 17));
            if (n == 4) *alpha = d[3] * 17;
            return 1;
        }
        if (n == 6 || n == 8) {
            *out = (uint32_t)((d[0] << 20) | (d[1] << 16) | (d[2] << 12) | (d[3] << 8) | (d[4] << 4) | d[5]);
            if (n == 8) *alpha = d[6] * 16 + d[7];
            return 1;
        }
        return 0;
    }
    if (strncmp(v, "rgb", 3) == 0) {
        const char *p = strchr(v, '(');
        if (!p) return 0;
        double c[4] = {0, 0, 0, 1};
        p++;
        for (int i = 0; i < 4; i++) {
            while (*p && (is_ws(*p) || *p == ',' || *p == '/')) p++;
            char *e;
            c[i] = strtod(p, &e);
            if (e == p) break;
            if (*e == '%') { c[i] = i < 3 ? c[i] * 2.55 : c[i] / 100; e++; }
            p = e;
        }
        *out = (uint32_t)(((int)c[0] & 255) << 16 | ((int)c[1] & 255) << 8 | ((int)c[2] & 255));
        *alpha = (int)(c[3] * 255);
        return 1;
    }
    if (strncmp(v, "transparent", 11) == 0) { *out = 0; *alpha = 0; return 1; }
    for (size_t i = 0; i < sizeof k_colors / sizeof k_colors[0]; i++) {
        size_t n = strlen(k_colors[i].n);
        if (strncmp(v, k_colors[i].n, n) == 0 && !is_ident(v[n])) {
            *out = k_colors[i].c;
            return 1;
        }
    }
    return 0;
}

/* The first token of a value: "a b" -> "a". */
static int word_is(const char *v, const char *w)
{
    while (is_ws(*v)) v++;
    size_t n = strlen(w);
    return strncmp(v, w, n) == 0 && !is_ident(v[n]);
}

static int has_word(const char *v, const char *w)
{
    size_t n = strlen(w);
    for (const char *p = v; (p = strstr(p, w)) != NULL; p += n) {
        if ((p == v || !is_ident(p[-1])) && !is_ident(p[n])) return 1;
    }
    return 0;
}

/* margin/padding shorthand: 1-4 lengths */
static void box4(const char *v, len_t out[4], int font_px, int allow_auto)
{
    len_t l[4];
    int n = 0;
    const char *p = v;
    while (*p && n < 4) {
        while (is_ws(*p)) p++;
        if (!*p) break;
        if (parse_len(p, &l[n], font_px, allow_auto)) n++;
        else break;
        while (*p && !is_ws(*p)) p++;
    }
    if (n == 0) return;
    if (n == 1) l[1] = l[2] = l[3] = l[0];
    else if (n == 2) { l[2] = l[0]; l[3] = l[1]; }
    else if (n == 3) l[3] = l[1];
    for (int i = 0; i < 4; i++) out[i] = l[i];
}

static void apply_font_size(style_t *st, const char *v, int parent_px)
{
    len_t l;
    if (word_is(v, "small")) st->font_px = (uint8_t)(BASE_FONT * 13 / 16);
    else if (word_is(v, "x-small")) st->font_px = (uint8_t)(BASE_FONT * 10 / 16);
    else if (word_is(v, "medium")) st->font_px = BASE_FONT;
    else if (word_is(v, "large")) st->font_px = (uint8_t)(BASE_FONT * 18 / 16);
    else if (word_is(v, "x-large")) st->font_px = (uint8_t)(BASE_FONT * 24 / 16);
    else if (word_is(v, "xx-large")) st->font_px = (uint8_t)(BASE_FONT * 32 / 16);
    else if (word_is(v, "smaller")) st->font_px = (uint8_t)(parent_px * 5 / 6);
    else if (word_is(v, "larger")) st->font_px = (uint8_t)(parent_px * 6 / 5);
    else if (parse_len(v, &l, parent_px, 0)) {
        int px = l.pct ? parent_px * l.v / 1000 : l.v;
        if (px < 12) px = 12; /* nothing smaller than legible on this glass */
        if (px > 60) px = 60;
        st->font_px = (uint8_t)px;
    }
}

static void apply(style_t *st, const decl_t *d, const style_t *parent)
{
    const char *v = d->value;
    int fp = st->font_px;
    uint32_t col;
    int alpha;
    if (word_is(v, "inherit") && parent) {
        /* only the inherited-by-default properties matter here */
        return;
    }
    switch (d->prop) {
    case P_display:
        if (word_is(v, "none")) st->display = D_NONE;
        else if (word_is(v, "block") || word_is(v, "flow-root")) st->display = D_BLOCK;
        else if (word_is(v, "inline")) st->display = D_INLINE;
        else if (word_is(v, "inline-block")) st->display = D_INLINE_BLOCK;
        else if (word_is(v, "list-item")) st->display = D_LIST_ITEM;
        else if (word_is(v, "flex") || word_is(v, "inline-flex")) st->display = D_FLEX;
        else if (word_is(v, "grid") || word_is(v, "inline-grid")) st->display = D_GRID;
        else if (word_is(v, "table") || word_is(v, "inline-table")) st->display = D_TABLE;
        else if (word_is(v, "table-row")) st->display = D_ROW;
        else if (word_is(v, "table-cell")) st->display = D_CELL;
        else if (word_is(v, "contents")) st->display = D_CONTENTS;
        else if (word_is(v, "table-row-group") || word_is(v, "table-header-group") ||
                 word_is(v, "table-footer-group")) st->display = D_BLOCK;
        break;
    case P_color:
        if (parse_color(v, &col, &alpha) && alpha > 0) st->color = col;
        break;
    case P_background:
    case P_background_color:
        if (word_is(v, "none")) { st->has_bg = 0; break; }
        if (parse_color(v, &col, &alpha)) {
            st->has_bg = alpha > 128;
            st->bg = col;
        }
        break;
    case P_font_size: apply_font_size(st, v, parent ? parent->font_px : BASE_FONT); break;
    case P_font_weight:
        st->bold = word_is(v, "bold") || word_is(v, "bolder") || atoi(v) >= 600;
        break;
    case P_font_style: st->italic = word_is(v, "italic") || word_is(v, "oblique"); break;
    case P_font_family: st->mono = has_word(v, "monospace") || has_word(v, "courier"); break;
    case P_font:
        if (has_word(v, "bold")) st->bold = 1;
        if (has_word(v, "italic")) st->italic = 1;
        {
            /* the size is the token before the family, possibly size/line */
            const char *p = v;
            while (*p) {
                while (is_ws(*p)) p++;
                if ((*p >= '0' && *p <= '9') || *p == '.') {
                    apply_font_size(st, p, parent ? parent->font_px : BASE_FONT);
                    break;
                }
                while (*p && !is_ws(*p)) p++;
            }
        }
        break;
    case P_text_decoration:
    case P_text_decoration_line:
        st->underline = has_word(v, "underline");
        st->strike = has_word(v, "line-through");
        break;
    case P_white_space:
        st->white_space = word_is(v, "pre") ? WS_PRE : word_is(v, "nowrap") ? WS_NOWRAP
                        : (word_is(v, "pre-wrap") || word_is(v, "pre-line") || word_is(v, "break-spaces")) ? WS_PRE_WRAP
                        : WS_NORMAL;
        break;
    case P_text_align:
        st->text_align = word_is(v, "center") ? TA_CENTER
                       : (word_is(v, "right") || word_is(v, "end")) ? TA_RIGHT : TA_LEFT;
        break;
    case P_list_style:
    case P_list_style_type:
        if (has_word(v, "none")) st->list_style = LS_NONE;
        else if (has_word(v, "decimal")) st->list_style = LS_DECIMAL;
        else if (has_word(v, "square")) st->list_style = LS_SQUARE;
        else if (has_word(v, "circle")) st->list_style = LS_CIRCLE;
        else if (has_word(v, "disc")) st->list_style = LS_DISC;
        break;
    case P_visibility: st->hidden = word_is(v, "hidden") || word_is(v, "collapse"); break;
    case P_content_visibility: if (word_is(v, "hidden")) st->display = D_NONE; break;
    case P_opacity: if (strtod(v, NULL) < 0.05 && (*v == '0' || *v == '.')) st->hidden = 1; break;
    case P_position:
        st->position = word_is(v, "relative") ? POS_RELATIVE : word_is(v, "absolute") ? POS_ABSOLUTE
                     : word_is(v, "fixed") ? POS_FIXED : word_is(v, "sticky") ? POS_STICKY : POS_STATIC;
        break;
    case P_float: st->floating = word_is(v, "left") || word_is(v, "right"); break;
    case P_margin: box4(v, st->margin, fp, 1); break;
    case P_margin_top: parse_len(v, &st->margin[0], fp, 1); break;
    case P_margin_right: parse_len(v, &st->margin[1], fp, 1); break;
    case P_margin_bottom: parse_len(v, &st->margin[2], fp, 1); break;
    case P_margin_left: parse_len(v, &st->margin[3], fp, 1); break;
    case P_margin_inline: { len_t t[4]; box4(v, t, fp, 1); st->margin[3] = t[0]; st->margin[1] = t[1]; break; }
    case P_margin_block: { len_t t[4]; box4(v, t, fp, 1); st->margin[0] = t[0]; st->margin[2] = t[1]; break; }
    case P_padding: box4(v, st->padding, fp, 0); break;
    case P_padding_top: parse_len(v, &st->padding[0], fp, 0); break;
    case P_padding_right: parse_len(v, &st->padding[1], fp, 0); break;
    case P_padding_bottom: parse_len(v, &st->padding[2], fp, 0); break;
    case P_padding_left: parse_len(v, &st->padding[3], fp, 0); break;
    case P_padding_inline: { len_t t[4]; box4(v, t, fp, 0); st->padding[3] = t[0]; st->padding[1] = t[1]; break; }
    case P_padding_block: { len_t t[4]; box4(v, t, fp, 0); st->padding[0] = t[0]; st->padding[2] = t[1]; break; }
    case P_width: parse_len(v, &st->width, fp, 1); break;
    case P_max_width: parse_len(v, &st->max_width, fp, 1); break;
    case P_min_width: parse_len(v, &st->min_width, fp, 1); break;
    case P_height: parse_len(v, &st->height, fp, 1); break;
    case P_max_height: parse_len(v, &st->max_height, fp, 1); break;
    case P_left: parse_len(v, &st->left, fp, 1); break;
    case P_top: parse_len(v, &st->top, fp, 1); break;
    case P_inset: { len_t t[4]; box4(v, t, fp, 1); st->top = t[0]; st->left = t[3]; break; }
    case P_border:
    case P_border_top:
    case P_border_bottom:
    case P_border_left:
    case P_border_right:
        if (word_is(v, "none") || word_is(v, "0")) {
            if (d->prop == P_border) st->border_w = 0;
            break;
        }
        {
            len_t l;
            const char *p = v;
            int w = 1;
            while (*p) {
                while (is_ws(*p)) p++;
                if (parse_len(p, &l, fp, 0) && !l.pct) w = l.v > 0 ? 1 : 0;
                if (parse_color(p, &col, &alpha) && alpha > 0) st->border_color = col;
                while (*p && !is_ws(*p)) p++;
            }
            if (d->prop == P_border) st->border_w = (uint8_t)w;
        }
        break;
    case P_border_width: { len_t l; if (parse_len(v, &l, fp, 0)) st->border_w = l.v > 0; break; }
    case P_border_color: if (parse_color(v, &col, &alpha)) st->border_color = col; break;
    case P_line_height: {
        char *e;
        double x = strtod(v, &e);
        if (e != v && (*e == 0 || is_ws(*e))) st->line_px = (int16_t)(x * st->font_px);
        else { len_t l; if (parse_len(v, &l, fp, 0) && !l.pct) st->line_px = l.v; }
        if (word_is(v, "normal")) st->line_px = 0;
        break;
    }
    case P_flex_direction:
    case P_flex_flow:
        st->flex_row = !(has_word(v, "column") || has_word(v, "column-reverse"));
        if (has_word(v, "wrap")) st->flex_wrap = 1;
        break;
    case P_flex_wrap: st->flex_wrap = word_is(v, "wrap") || word_is(v, "wrap-reverse"); break;
    case P_flex: {
        if (word_is(v, "none")) { st->flex_grow = 0; break; }
        char *e;
        double g = strtod(v, &e);
        if (e != v) st->flex_grow = (int16_t)(g * 100);
        if (word_is(v, "auto")) st->flex_grow = 100;
        break;
    }
    case P_flex_grow: st->flex_grow = (int16_t)(strtod(v, NULL) * 100); break;
    case P_flex_basis: parse_len(v, &st->flex_basis, fp, 1); break;
    case P_order: st->order = (int16_t)atoi(v); break;
    case P_grid_template_columns: {
        int n = 0;
        const char *rep = strstr(v, "repeat(");
        if (rep) {
            n = atoi(rep + 7);
            if (n <= 0) n = 3; /* auto-fill/auto-fit */
        } else {
            int depth = 0, in = 0;
            for (const char *p = v; *p; p++) {
                if (*p == '(') depth++;
                else if (*p == ')') depth--;
                else if (*p == '[') { while (*p && *p != ']') p++; if (!*p) break; continue; }
                if (depth == 0) {
                    if (!is_ws(*p) && !in) { n++; in = 1; }
                    else if (is_ws(*p)) in = 0;
                }
            }
        }
        st->grid_cols = (uint8_t)(n > 12 ? 12 : n);
        break;
    }
    case P_text_transform: st->uppercase = word_is(v, "uppercase"); break;
    case P_clip:
        if (strncmp(v, "rect(", 5) == 0 && (strstr(v, "0 0 0 0") || strstr(v, "1px") ||
                                            strstr(v, "0px,0px") || strstr(v, "0,0,0,0"))) {
            st->clipped = 1;
        }
        break;
    case P_clip_path:
        if (strstr(v, "inset(50%") || strstr(v, "inset(100%")) st->clipped = 1;
        break;
    case P_overflow: break;
    }
}

/* ---- UA defaults --------------------------------------------------------- */

static int s_scripting;

static void ua_defaults(style_t *st, const node_t *n, const style_t *parent)
{
    int t = n->tag;
    int fp = st->font_px;
    switch (t) {
    case T_html: case T_body: case T_div: case T_p: case T_ul: case T_ol:
    case T_dl: case T_dd: case T_dt: case T_form: case T_fieldset: case T_legend:
    case T_header: case T_footer: case T_nav: case T_main: case T_article:
    case T_section: case T_aside: case T_figure: case T_figcaption:
    case T_blockquote: case T_pre: case T_address: case T_details:
    case T_summary: case T_center: case T_hr: case T_menu: case T_hgroup:
    case T_caption: case T_thead: case T_tbody: case T_tfoot:
    case T_dialog: case T_frameset: case T_noframes:
    case T_h1: case T_h2: case T_h3: case T_h4: case T_h5: case T_h6:
        st->display = D_BLOCK;
        break;
    case T_li: st->display = D_LIST_ITEM; break;
    case T_table: st->display = D_TABLE; st->text_align = TA_LEFT; break; /* tables do not inherit it (quirks, and in practice) */
    case T_tr: st->display = D_ROW; break;
    case T_td: case T_th: st->display = D_CELL; break;
    case T_head: case T_script: case T_style: case T_title: case T_meta:
    case T_link: case T_template: case T_base: case T_param: case T_source:
    case T_track: case T_area: case T_option: case T_optgroup: case T_colgroup:
    case T_col: case T_canvas: case T_audio: case T_math: case T_frame:
        st->display = D_NONE;
        break;
    case T_noscript:
        /* what a page says to a browser without scripts */
        st->display = s_scripting ? D_NONE : D_BLOCK;
        break;
    default:
        st->display = D_INLINE;
        break;
    }
    if (n->name && strcmp(n->name, "dialog") == 0 && !node_attr(n, "open")) st->display = D_NONE;
    if (node_attr(n, "hidden")) st->display = D_NONE;
    if (t == T_input) {
        const char *ty = node_attr(n, "type");
        if (ty && strcmp(ty, "hidden") == 0) st->display = D_NONE;
    }
    len_t em1 = {(int16_t)fp, 0, 1};
    switch (t) {
    case T_p: case T_dl: case T_figure:
        st->margin[0] = st->margin[2] = em1;
        break;
    case T_ul: case T_ol: {
        int nested = parent && (parent->list_style != LS_NONE) && n->parent &&
                     (n->parent->tag == T_li);
        if (!nested) st->margin[0] = st->margin[2] = em1;
        st->padding[3] = (len_t){(int16_t)(fp * 3 / 2), 0, 1};
        st->list_style = t == T_ol ? LS_DECIMAL : (nested ? LS_CIRCLE : LS_DISC);
        break;
    }
    case T_blockquote:
        st->margin[0] = st->margin[2] = em1;
        st->margin[3] = st->margin[1] = (len_t){(int16_t)(fp / 2), 0, 1};
        st->padding[3] = (len_t){(int16_t)(fp / 2), 0, 1};
        st->border_w = 1;
        st->border_color = 0xC0C0C0;
        break;
    case T_dd: st->margin[3] = (len_t){(int16_t)(fp * 3 / 2), 0, 1}; break;
    case T_pre: st->margin[0] = st->margin[2] = em1; st->white_space = WS_PRE; st->mono = 1; break;
    case T_h1: case T_h2: case T_h3: case T_h4: case T_h5: case T_h6: {
        static const uint8_t k_size[6] = {32, 24, 19, 16, 13, 11}; /* CSS px */
        static const uint8_t k_margin[6] = {67, 83, 100, 133, 167, 233}; /* em*100 */
        int i = t - T_h1;
        st->font_px = (uint8_t)to_device(k_size[i]);
        st->bold = 1;
        int m = st->font_px * k_margin[i] / 100;
        st->margin[0] = st->margin[2] = (len_t){(int16_t)(m * 2 / 3), 0, 1};
        break;
    }
    case T_b: case T_strong: case T_dt: case T_summary: case T_legend:
        st->bold = 1;
        break;
    case T_i: case T_em: case T_cite: case T_var: case T_dfn: case T_address:
        st->italic = 1;
        break;
    case T_u: case T_ins: st->underline = 1; break;
    case T_s: case T_strike: case T_del: st->strike = 1; break;
    case T_a:
        if (node_attr(n, "href")) {
            st->color = 0x1A4FD6;
            st->underline = 1;
        }
        break;
    case T_code: case T_kbd: case T_samp: case T_tt: st->mono = 1; break;
    case T_small: case T_sup: case T_sub:
        st->font_px = (uint8_t)(fp * 5 / 6 < 14 ? 14 : fp * 5 / 6);
        break;
    case T_big: st->font_px = (uint8_t)(fp * 6 / 5); break;
    case T_mark: st->has_bg = 1; st->bg = 0xFFF59D; break;
    case T_center: st->text_align = TA_CENTER; break;
    case T_hr:
        st->margin[0] = st->margin[2] = (len_t){(int16_t)(fp / 2), 0, 1};
        st->border_w = 1;
        st->border_color = 0xB0B0B0;
        break;
    case T_td: case T_th:
        st->padding[0] = st->padding[1] = st->padding[2] = st->padding[3] = (len_t){3, 0, 1};
        if (t == T_th) st->bold = 1;
        break;
    case T_nobr: st->white_space = WS_NOWRAP; break;
    default: break;
    }
}

/* ---- the cascade --------------------------------------------------------- */

typedef struct {
    const decl_t *d;
    uint32_t key; /* importance, specificity, order */
} hit_t;

static int hit_cmp(const void *a, const void *b)
{
    uint32_t x = ((const hit_t *)a)->key, y = ((const hit_t *)b)->key;
    return x < y ? -1 : x > y;
}

static void inherit(style_t *st, const style_t *p)
{
    memset(st, 0, sizeof *st);
    if (p) {
        st->font_px = p->font_px;
        st->bold = p->bold;
        st->italic = p->italic;
        st->mono = p->mono;
        st->white_space = p->white_space;
        st->text_align = p->text_align;
        st->list_style = p->list_style;
        st->hidden = p->hidden;
        st->color = p->color;
        st->line_px = p->line_px;
        st->uppercase = p->uppercase;
        /* text-decoration is not inherited, but it draws through children */
        st->underline = p->underline;
        st->strike = p->strike;
    } else {
        st->font_px = BASE_FONT;
        st->color = 0x1A1A1A;
        st->list_style = LS_DISC;
    }
    st->flex_row = 1;
    st->flex_grow = 0;
}

static hit_t *s_hits;
static int s_hits_cap;

static int push_hit(int *n, const decl_t *d, uint32_t key)
{
    if (*n == s_hits_cap) {
        int nc = s_hits_cap ? s_hits_cap * 2 : 128;
        hit_t *h = (hit_t *)br_realloc(s_hits, (size_t)nc * sizeof(hit_t));
        if (!h) return -1;
        s_hits = h;
        s_hits_cap = nc;
    }
    s_hits[*n].d = d;
    s_hits[*n].key = key;
    (*n)++;
    return 0;
}

/* ---- ancestors, as a counting bloom filter ------------------------------- */

#define BLOOM_BITS 2048
static uint8_t s_bloom[BLOOM_BITS];

static void bloom_add(uint32_t h, int d)
{
    s_bloom[h & (BLOOM_BITS - 1)] += (uint8_t)d;
    s_bloom[(h >> 11) & (BLOOM_BITS - 1)] += (uint8_t)d;
}

static int bloom_may(uint32_t h)
{
    return s_bloom[h & (BLOOM_BITS - 1)] && s_bloom[(h >> 11) & (BLOOM_BITS - 1)];
}

/* ---- the rule index ------------------------------------------------------ */

typedef struct bucket {
    uint8_t kind;
    const char *key;
    size_t klen;
    rule_t **v;
    int n, cap;
} bucket_t;

static bucket_t *s_tab;
static int s_tab_size;
static bucket_t s_univ;

static uint32_t hash_key(int kind, const char *s, size_t n)
{
    uint32_t h = 2166136261u ^ (uint32_t)kind;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h;
}

static const bucket_t *bucket_find(int kind, const char *key, size_t n)
{
    if (!s_tab || !key || !n) return NULL;
    uint32_t h = hash_key(kind, key, n) & (uint32_t)(s_tab_size - 1);
    while (s_tab[h].key) {
        if (s_tab[h].kind == kind && s_tab[h].klen == n && memcmp(s_tab[h].key, key, n) == 0) {
            return &s_tab[h];
        }
        h = (h + 1) & (uint32_t)(s_tab_size - 1);
    }
    return NULL;
}

static int bucket_push(bucket_t *b, rule_t *r)
{
    if (b->n == b->cap) {
        int nc = b->cap ? b->cap * 2 : 4;
        rule_t **v = (rule_t **)br_realloc(b->v, (size_t)nc * sizeof(rule_t *));
        if (!v) return -1;
        b->v = v;
        b->cap = nc;
    }
    b->v[b->n++] = r;
    return 0;
}

static void index_free(void)
{
    for (int i = 0; i < s_tab_size; i++) br_free(s_tab[i].v);
    br_free(s_tab);
    br_free(s_univ.v);
    s_tab = NULL;
    s_tab_size = 0;
    memset(&s_univ, 0, sizeof s_univ);
}

static int index_build(css_ctx_t *c)
{
    index_free();
    int size = 64;
    while (size < c->rules * 2) size *= 2;
    s_tab = (bucket_t *)br_malloc((size_t)size * sizeof(bucket_t));
    if (!s_tab) return -1;
    memset(s_tab, 0, (size_t)size * sizeof(bucket_t));
    s_tab_size = size;
    for (css_sheet_t *sh = c->sheets; sh; sh = sh->next) {
        for (int i = 0; i < sh->n; i++) {
            rule_t *r = &sh->rules[i];
            if (r->key_kind == SS_ANY || !r->key) {
                if (bucket_push(&s_univ, r)) return -1;
                continue;
            }
            size_t kl = strlen(r->key);
            uint32_t h = hash_key(r->key_kind, r->key, kl) & (uint32_t)(size - 1);
            while (s_tab[h].key && !(s_tab[h].kind == r->key_kind && s_tab[h].klen == kl &&
                                     memcmp(s_tab[h].key, r->key, kl) == 0)) {
                h = (h + 1) & (uint32_t)(size - 1);
            }
            if (!s_tab[h].key) {
                s_tab[h].kind = r->key_kind;
                s_tab[h].key = r->key;
                s_tab[h].klen = kl;
            }
            if (bucket_push(&s_tab[h], r)) return -1;
        }
    }
    return 0;
}

static arena_t s_tmp; /* inline style declarations, for one cascade */

static int compute_node(css_ctx_t *c, arena_t *a, node_t *n, const style_t *parent)
{
    /* a second cascade (a script changed the page) reuses the first's room */
    style_t *st = n->style ? n->style : (style_t *)arena_alloc(a, sizeof(style_t));
    if (!st) return -1;
    inherit(st, parent);
    ua_defaults(st, n, parent);

    int nh = 0;
    const char *id = node_attr(n, "id");
    const char *cls = node_attr(n, "class");
    /* candidates: rules keyed on this tag, this id, each class, and the
     * unkeyed ones - the index makes this a handful instead of every rule */
    const bucket_t *cand[40];
    int nc = 0;
    if (s_univ.n) cand[nc++] = &s_univ;
    const bucket_t *b = bucket_find(SS_TAG, n->tag ? tag_name(n->tag) : n->name, n->tag ? strlen(tag_name(n->tag)) : (n->name ? strlen(n->name) : 0));
    if (b) cand[nc++] = b;
    if (id && (b = bucket_find(SS_ID, id, strlen(id))) != NULL) cand[nc++] = b;
    if (cls) {
        for (const char *p = cls; *p && nc < 40;) {
            while (*p && is_ws(*p)) p++;
            const char *s = p;
            while (*p && !is_ws(*p)) p++;
            if (p > s && (b = bucket_find(SS_CLASS, s, (size_t)(p - s))) != NULL) {
                int dup = 0;
                for (int k = 0; k < nc; k++) if (cand[k] == b) dup = 1;
                if (!dup) cand[nc++] = b;
            }
        }
    }
    for (int bi = 0; bi < nc; bi++) {
        for (int i = 0; i < cand[bi]->n; i++) {
            rule_t *r = cand[bi]->v[i];
            int miss = 0;
            for (int q = 0; q < r->nanc; q++) {
                if (!bloom_may(r->anc[q])) { miss = 1; break; }
            }
            if (miss || !match_sel(r->sel, n)) continue;
            uint32_t spec = r->spec > 0xFFFFF ? 0xFFFFF : r->spec;
            for (int k = 0; k < r->ndecls; k++) {
                uint32_t key = ((uint32_t)r->decls[k].important << 31) |
                               ((spec >> 8) << 19) | ((spec & 0xFF) << 16) |
                               (r->order & 0xFFFF);
                if (push_hit(&nh, &r->decls[k], key)) return -1;
            }
        }
    }
    /* the style attribute: above every selector, below !important */
    decl_t inl[48];
    int ni = 0;
    const char *sa = node_attr(n, "style");
    if (sa) {
        parser_t ps = {sa, sa + strlen(sa), &s_tmp, c, 0};
        ni = parse_decls(&ps, sa + strlen(sa), inl, 48);
        for (int k = 0; k < ni; k++) {
            uint32_t key = ((uint32_t)inl[k].important << 31) | (0x7FFu << 19) | 0xFFFF;
            if (push_hit(&nh, &inl[k], key)) return -1;
        }
    }
    if (nh > 1) qsort(s_hits, (size_t)nh, sizeof(hit_t), hit_cmp);
    /* font-size first: em lengths in the others depend on it */
    for (int k = 0; k < nh; k++) {
        if (s_hits[k].d->prop == P_font_size || s_hits[k].d->prop == P_font) apply(st, s_hits[k].d, parent);
    }
    for (int k = 0; k < nh; k++) {
        if (s_hits[k].d->prop != P_font_size) apply(st, s_hits[k].d, parent);
    }
    /* an element moved off screen or squeezed to nothing is not content */
    if ((st->position == POS_ABSOLUTE || st->position == POS_FIXED) &&
        ((st->left.set && !st->left.pct && st->left.v < -500) ||
         (st->top.set && !st->top.pct && st->top.v < -500) ||
         (st->width.set && !st->width.pct && st->width.v >= 0 && st->width.v <= 2) ||
         (st->height.set && !st->height.pct && st->height.v >= 0 && st->height.v <= 2))) {
        st->clipped = 1;
    }
    if (st->clipped) st->display = D_NONE;
    n->style = st;
    return 0;
}

static void bloom_node(const node_t *n, int d)
{
    const char *nm = n->tag ? tag_name(n->tag) : n->name;
    if (nm) bloom_add(key_hash(SS_TAG, nm, strlen(nm)), d);
    const char *id = node_attr(n, "id");
    if (id) bloom_add(key_hash(SS_ID, id, strlen(id)), d);
    const char *cls = node_attr(n, "class");
    if (cls) {
        for (const char *p = cls; *p;) {
            while (*p && is_ws(*p)) p++;
            const char *st = p;
            while (*p && !is_ws(*p)) p++;
            if (p > st) bloom_add(key_hash(SS_CLASS, st, (size_t)(p - st)), d);
        }
    }
}

static int walk(css_ctx_t *c, arena_t *a, node_t *n, const style_t *parent)
{
    if (n->type == N_ELEM) bloom_node(n, 1);
    for (node_t *ch = n->first; ch; ch = ch->next) {
        if (ch->type != N_ELEM) continue;
        if (compute_node(c, a, ch, parent)) return -1;
        if (ch->style->display == D_NONE) continue; /* nothing inside matters */
        if (walk(c, a, ch, ch->style)) return -1;
    }
    if (n->type == N_ELEM) bloom_node(n, -1);
    return 0;
}

int css_compute(css_ctx_t *c, doc_t *doc)
{
    if (index_build(c)) return -1;
    memset(s_bloom, 0, sizeof s_bloom);
    s_scripting = c->scripting;
    int r = walk(c, &doc->arena, doc->root, NULL);
    arena_free(&s_tmp);
    index_free();
    br_free(s_hits);
    s_hits = NULL;
    s_hits_cap = 0;
    return r;
}

/* ---- selectors for scripts (querySelector, matches) ---------------------- */

struct css_sel {
    int n;
    compound_t *v[16];
};

css_sel_t *css_sel_parse(arena_t *a, const char *text, size_t len)
{
    css_sel_t *sel = (css_sel_t *)arena_alloc(a, sizeof(css_sel_t));
    if (!sel) return NULL;
    parser_t ps = {text, text + len, a, NULL, 0};
    uint32_t specs[16];
    sel->n = parse_selectors(&ps, text + len, sel->v, specs, 16);
    return sel->n > 0 ? sel : NULL;
}

int css_sel_match(const css_sel_t *sel, const node_t *n)
{
    if (!sel || !n || n->type != N_ELEM) return 0;
    for (int i = 0; i < sel->n; i++)
        if (match_sel(sel->v[i], n)) return 1;
    return 0;
}
