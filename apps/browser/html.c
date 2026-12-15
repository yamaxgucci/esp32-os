/*
 * ArgonOS browser - HTML tokenizer and tree builder.  See html.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "html.h"
#include "br.h"

#include <string.h>

/* ---- arena --------------------------------------------------------------- */

struct arena_chunk {
    arena_chunk_t *next;
    size_t size, used;
    /* data follows, 8-aligned */
};

#define CHUNK_DEFAULT (32 * 1024)

void *arena_alloc(arena_t *a, size_t n)
{
    n = (n + 7) & ~(size_t)7;
    arena_chunk_t *c = a->head;
    if (c == NULL || c->used + n > c->size) {
        size_t sz = n > CHUNK_DEFAULT / 2 ? n : CHUNK_DEFAULT;
        c = (arena_chunk_t *)br_malloc(sizeof(arena_chunk_t) + sz);
        if (c == NULL) {
            return NULL;
        }
        c->size = sz;
        c->used = 0;
        c->next = a->head;
        a->head = c;
        a->total += sz;
    }
    void *p = (uint8_t *)(c + 1) + c->used;
    c->used += n;
    a->used += n;
    return p;
}

char *arena_strndup(arena_t *a, const char *s, size_t n)
{
    char *d = (char *)arena_alloc(a, n + 1);
    if (d) {
        memcpy(d, s, n);
        d[n] = 0;
    }
    return d;
}

void arena_free(arena_t *a)
{
    arena_chunk_t *c = a->head;
    while (c) {
        arena_chunk_t *n = c->next;
        br_free(c);
        c = n;
    }
    a->head = NULL;
    a->used = a->total = 0;
}

/* ---- tags ---------------------------------------------------------------- */

static const char *const k_tags[] = {
    "",
#define X(n) #n,
    TAGS(X)
#undef X
};

const char *tag_name(int tag)
{
    return (tag > 0 && tag < T__COUNT) ? k_tags[tag] : "";
}

int tag_lookup(const char *name, size_t len)
{
    for (int i = 1; i < T__COUNT; i++) {
        if (strlen(k_tags[i]) == len && memcmp(k_tags[i], name, len) == 0) {
            return i;
        }
    }
    return T_OTHER;
}

static int is_void(int t)
{
    switch (t) {
    case T_area: case T_base: case T_br: case T_col: case T_embed: case T_hr:
    case T_img: case T_input: case T_link: case T_meta: case T_source:
    case T_track: case T_wbr: case T_param: case T_frame:
        return 1;
    default:
        return 0;
    }
}

/* Elements whose start closes an open <p>. */
static int closes_p(int t)
{
    switch (t) {
    case T_address: case T_article: case T_aside: case T_blockquote:
    case T_div: case T_dl: case T_fieldset: case T_figure: case T_footer:
    case T_form: case T_h1: case T_h2: case T_h3: case T_h4: case T_h5:
    case T_h6: case T_header: case T_hr: case T_main: case T_nav: case T_ol:
    case T_p: case T_pre: case T_section: case T_table: case T_ul:
    case T_details: case T_menu: case T_figcaption: case T_hgroup:
        return 1;
    default:
        return 0;
    }
}

/* ---- UTF-8 and charsets -------------------------------------------------- */

uint32_t utf8_next(const char **pp, const char *end)
{
    const uint8_t *p = (const uint8_t *)*pp;
    uint32_t c = *p++;
    if (c >= 0x80) {
        int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (n == 0 || (const char *)p + n > end) {
            *pp = (const char *)p;
            return c; /* stray byte: Latin-1 */
        }
        uint32_t v = c & (0x3F >> n);
        for (int i = 0; i < n; i++) {
            if ((p[i] & 0xC0) != 0x80) {
                *pp = (const char *)p;
                return c;
            }
            v = (v << 6) | (p[i] & 0x3F);
        }
        p += n;
        c = v;
    }
    *pp = (const char *)p;
    return c;
}

int utf8_put(char *o, uint32_t c)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | (c >> 6)); o[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) {
        o[0] = (char)(0xE0 | (c >> 12)); o[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        o[2] = (char)(0x80 | (c & 0x3F)); return 3;
    }
    o[0] = (char)(0xF0 | (c >> 18)); o[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((c >> 6) & 0x3F)); o[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

/* windows-1251 0x80..0xFF */
static const uint16_t k_cp1251[128] = {
    0x0402,0x0403,0x201A,0x0453,0x201E,0x2026,0x2020,0x2021,0x20AC,0x2030,0x0409,0x2039,0x040A,0x040C,0x040B,0x040F,
    0x0452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0xFFFD,0x2122,0x0459,0x203A,0x045A,0x045C,0x045B,0x045F,
    0x00A0,0x040E,0x045E,0x0408,0x00A4,0x0490,0x00A6,0x00A7,0x0401,0x00A9,0x0404,0x00AB,0x00AC,0x00AD,0x00AE,0x0407,
    0x00B0,0x00B1,0x0406,0x0456,0x0491,0x00B5,0x00B6,0x00B7,0x0451,0x2116,0x0454,0x00BB,0x0458,0x0405,0x0455,0x0457,
    0x0410,0x0411,0x0412,0x0413,0x0414,0x0415,0x0416,0x0417,0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,0x041F,
    0x0420,0x0421,0x0422,0x0423,0x0424,0x0425,0x0426,0x0427,0x0428,0x0429,0x042A,0x042B,0x042C,0x042D,0x042E,0x042F,
    0x0430,0x0431,0x0432,0x0433,0x0434,0x0435,0x0436,0x0437,0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,0x043F,
    0x0440,0x0441,0x0442,0x0443,0x0444,0x0445,0x0446,0x0447,0x0448,0x0449,0x044A,0x044B,0x044C,0x044D,0x044E,0x044F,
};

/* koi8-r 0xC0..0xFF (the letters; the box drawing below is rare in text) */
static const uint16_t k_koi8r[64] = {
    0x044E,0x0430,0x0431,0x0446,0x0434,0x0435,0x0444,0x0433,0x0445,0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,
    0x043F,0x044F,0x0440,0x0441,0x0442,0x0443,0x0436,0x0432,0x044C,0x044B,0x0437,0x0448,0x044D,0x0449,0x0447,0x044A,
    0x042E,0x0410,0x0411,0x0426,0x0414,0x0415,0x0424,0x0413,0x0425,0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,
    0x041F,0x042F,0x0420,0x0421,0x0422,0x0423,0x0416,0x0412,0x042C,0x042B,0x0417,0x0428,0x042D,0x0429,0x0427,0x042A,
};

static int ci_eq(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}

static const char *ci_find(const char *s, size_t len, const char *what)
{
    size_t n = strlen(what);
    for (size_t i = 0; i + n <= len; i++) {
        if (ci_eq(s + i, what, n)) return s + i;
    }
    return NULL;
}

/* The charset a <meta> in the first 4 KB declares, or NULL. */
static const char *sniff_charset(const char *s, size_t len)
{
    if (len > 4096) len = 4096;
    const char *p = ci_find(s, len, "charset=");
    if (p == NULL) return NULL;
    p += 8;
    while (*p == '"' || *p == '\'' || *p == ' ') p++;
    if (ci_eq(p, "windows-1251", 12) || ci_eq(p, "cp1251", 6)) return "windows-1251";
    if (ci_eq(p, "koi8-r", 6)) return "koi8-r";
    if (ci_eq(p, "utf-8", 5) || ci_eq(p, "utf8", 4)) return "utf-8";
    return NULL;
}

static char *to_utf8(arena_t *a, const char *s, size_t len, int koi, size_t *out_len)
{
    char *o = (char *)arena_alloc(a, len * 3 + 1);
    if (o == NULL) return NULL;
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        uint8_t c = (uint8_t)s[i];
        uint32_t cp = c;
        if (c >= 0x80) {
            if (koi) cp = c >= 0xC0 ? k_koi8r[c - 0xC0] : 0xFFFD;
            else cp = k_cp1251[c - 0x80];
        }
        n += (size_t)utf8_put(o + n, cp);
    }
    o[n] = 0;
    *out_len = n;
    return o;
}

/* ---- entities ------------------------------------------------------------ */

static const struct { const char *name; uint16_t cp; } k_ents[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''},
    {"nbsp", 0xA0}, {"copy", 0xA9}, {"reg", 0xAE}, {"laquo", 0xAB},
    {"raquo", 0xBB}, {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026},
    {"rsquo", 0x2019}, {"lsquo", 0x2018}, {"ldquo", 0x201C}, {"rdquo", 0x201D},
    {"bdquo", 0x201E}, {"sbquo", 0x201A}, {"bull", 0x2022}, {"middot", 0xB7},
    {"times", 0xD7}, {"divide", 0xF7}, {"deg", 0xB0}, {"euro", 0x20AC},
    {"pound", 0xA3}, {"yen", 0xA5}, {"cent", 0xA2}, {"trade", 0x2122},
    {"larr", 0x2190}, {"uarr", 0x2191}, {"rarr", 0x2192}, {"darr", 0x2193},
    {"thinsp", 0x2009}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"shy", 0xAD},
    {"zwj", 0x200D}, {"zwnj", 0x200C}, {"para", 0xB6}, {"sect", 0xA7},
    {"plusmn", 0xB1}, {"minus", 0x2212}, {"frac12", 0xBD}, {"frac14", 0xBC},
    {"frac34", 0xBE}, {"iexcl", 0xA1}, {"iquest", 0xBF}, {"prime", 0x2032},
    {"Prime", 0x2033}, {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"numero", 0x2116},
    {"dagger", 0x2020}, {"Dagger", 0x2021}, {"permil", 0x2030}, {"sup2", 0xB2},
    {"sup3", 0xB3}, {"micro", 0xB5}, {"not", 0xAC}, {"acute", 0xB4},
    {"eacute", 0xE9}, {"egrave", 0xE8}, {"agrave", 0xE0}, {"aacute", 0xE1},
    {"ouml", 0xF6}, {"uuml", 0xFC}, {"auml", 0xE4}, {"szlig", 0xDF},
    {"ccedil", 0xE7}, {"ntilde", 0xF1}, {"hearts", 0x2665}, {"check", 0x2713},
};

/* Decode entities from [s, s+len) into out (at most len bytes: an entity is
 * never shorter than its expansion).  Returns the new length. */
static int decode_entities(char *out, const char *s, int len)
{
    int n = 0;
    for (int i = 0; i < len;) {
        if (s[i] != '&') {
            out[n++] = s[i++];
            continue;
        }
        int j = i + 1;
        uint32_t cp = 0;
        int ok = 0;
        if (j < len && s[j] == '#') {
            j++;
            int hex = (j < len && (s[j] == 'x' || s[j] == 'X'));
            if (hex) j++;
            int digits = 0;
            while (j < len) {
                char c = s[j];
                int d = c >= '0' && c <= '9' ? c - '0'
                      : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : hex && c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (d < 0) break;
                cp = cp * (hex ? 16 : 10) + (uint32_t)d;
                if (cp > 0x10FFFF) cp = 0xFFFD;
                j++;
                digits++;
            }
            ok = digits > 0;
            if (cp == 0) cp = 0xFFFD;
        } else {
            int k = j;
            while (k < len && k - j < 10 &&
                   ((s[k] >= 'a' && s[k] <= 'z') || (s[k] >= 'A' && s[k] <= 'Z') ||
                    (s[k] >= '0' && s[k] <= '9'))) {
                k++;
            }
            for (size_t e = 0; e < sizeof k_ents / sizeof k_ents[0]; e++) {
                size_t el = strlen(k_ents[e].name);
                if ((int)el == k - j && memcmp(k_ents[e].name, s + j, el) == 0) {
                    cp = k_ents[e].cp;
                    ok = 1;
                    break;
                }
            }
            j = k;
        }
        if (!ok) {
            out[n++] = s[i++];
            continue;
        }
        if (j < len && s[j] == ';') j++;
        char buf[4];
        int bl = utf8_put(buf, cp);
        if (bl <= j - i) {
            memcpy(out + n, buf, (size_t)bl);
            n += bl;
        } else {
            /* "&#1;" can be shorter than its UTF-8; keep the source then */
            memcpy(out + n, s + i, (size_t)(j - i));
            n += j - i;
        }
        i = j;
    }
    return n;
}

/* ---- tree building ------------------------------------------------------- */

typedef struct {
    doc_t *doc;
    node_t *cur; /* current insertion point */
    int oom;
    node_t *stop; /* a fragment's parent: nothing closes past it */
} builder_t;

static node_t *new_node(builder_t *b, int type)
{
    node_t *n = (node_t *)arena_alloc(&b->doc->arena, sizeof(node_t));
    if (n == NULL) {
        b->oom = 1;
        return NULL;
    }
    memset(n, 0, sizeof *n);
    n->type = (uint8_t)type;
    return n;
}

static void append(node_t *parent, node_t *n)
{
    n->parent = parent;
    n->prev = parent->last;
    if (parent->last) parent->last->next = n;
    else parent->first = n;
    parent->last = n;
}

static node_t *s_stop; /* the builder's stop, for the helpers below */

static int in_scope(node_t *cur, int tag, int stop1, int stop2)
{
    for (node_t *n = cur; n && n != s_stop && n->type == N_ELEM; n = n->parent) {
        if (n->tag == tag) return 1;
        if (n->tag == stop1 || n->tag == stop2) return 0;
    }
    return 0;
}

static void close_to(builder_t *b, int tag)
{
    for (node_t *n = b->cur; n && n != b->stop && n->type == N_ELEM; n = n->parent) {
        if (n->tag == tag) {
            b->cur = n->parent;
            return;
        }
    }
}

static void add_text(builder_t *b, const char *s, int len, int raw)
{
    if (len <= 0) return;
    node_t *last = b->cur->last;
    char *buf;
    int n;
    if (last && last->type == N_TEXT) {
        /* merge with the previous text node (after a stray tag) */
        buf = (char *)arena_alloc(&b->doc->arena, (size_t)(last->text_len + len + 1));
        if (buf == NULL) { b->oom = 1; return; }
        memcpy(buf, last->text, (size_t)last->text_len);
        n = raw ? (memcpy(buf + last->text_len, s, (size_t)len), len)
                : decode_entities(buf + last->text_len, s, len);
        last->text = buf;
        last->text_len += n;
        buf[last->text_len] = 0;
        return;
    }
    node_t *t = new_node(b, N_TEXT);
    if (t == NULL) return;
    buf = (char *)arena_alloc(&b->doc->arena, (size_t)len + 1);
    if (buf == NULL) { b->oom = 1; return; }
    n = raw ? (memcpy(buf, s, (size_t)len), len) : decode_entities(buf, s, len);
    buf[n] = 0;
    t->text = buf;
    t->text_len = n;
    append(b->cur, t);
}

static void start_tag(builder_t *b, node_t *el)
{
    int t = el->tag;
    /* implied end tags */
    if (closes_p(t) && in_scope(b->cur, T_p, T_table, T_body)) {
        close_to(b, T_p);
    }
    if (t == T_li && in_scope(b->cur, T_li, T_ul, T_ol)) close_to(b, T_li);
    if ((t == T_dt || t == T_dd) && (in_scope(b->cur, T_dt, T_dl, 0) ||
                                     in_scope(b->cur, T_dd, T_dl, 0))) {
        if (in_scope(b->cur, T_dt, T_dl, 0)) close_to(b, T_dt);
        else close_to(b, T_dd);
    }
    if (t == T_tr && in_scope(b->cur, T_tr, T_table, 0)) close_to(b, T_tr);
    if ((t == T_td || t == T_th) &&
        (in_scope(b->cur, T_td, T_tr, T_table) || in_scope(b->cur, T_th, T_tr, T_table))) {
        if (in_scope(b->cur, T_td, T_tr, T_table)) close_to(b, T_td);
        else close_to(b, T_th);
    }
    if ((t == T_thead || t == T_tbody || t == T_tfoot) &&
        in_scope(b->cur, T_tr, T_table, 0)) {
        close_to(b, T_tr);
    }
    if (t == T_option && b->cur->tag == T_option) close_to(b, T_option);
    if (t == T_a && in_scope(b->cur, T_a, 0, 0)) close_to(b, T_a); /* no nested links */

    append(b->cur, el);
    b->doc->elements++;
    if (t == T_html && !b->doc->html) b->doc->html = el;
    if (t == T_head && !b->doc->head) b->doc->head = el;
    if (t == T_body && !b->doc->body) b->doc->body = el;
    if (!is_void(t)) b->cur = el;
}

static void end_tag(builder_t *b, int tag, const char *name, size_t nl)
{
    if (tag == T_br) {
        /* </br> is a <br> */
        node_t *el = new_node(b, N_ELEM);
        if (el) {
            el->tag = T_br;
            el->name = "br";
            append(b->cur, el);
        }
        return;
    }
    if (tag == T_p && !in_scope(b->cur, T_p, T_table, T_body)) {
        return;
    }
    for (node_t *n = b->cur; n && n != b->stop && n->type == N_ELEM; n = n->parent) {
        if (n->tag == tag && (tag != T_OTHER ||
                              (strlen(n->name) == nl && memcmp(n->name, name, nl) == 0))) {
            b->cur = n->parent;
            return;
        }
        /* do not close across a table or the body for a stray end tag */
        if (n->tag == T_table && tag != T_table) return;
    }
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static int is_name(char c) { return !is_space(c) && c != '>' && c != '/' && c != '=' && c; }

static int raw_text(int t)
{
    return t == T_script || t == T_style || t == T_textarea || t == T_title ||
           t == T_noscript || t == T_template;
}

static void parse_run(builder_t *bp, const char *src, size_t len);

int html_parse(doc_t *doc, const char *src, size_t len, const char *charset)
{
    memset(doc, 0, sizeof *doc);
    builder_t b = {doc, NULL, 0, NULL};
    doc->root = new_node(&b, N_DOC);
    if (doc->root == NULL) return -1;
    b.cur = doc->root;

    if (charset == NULL) charset = sniff_charset(src, len);
    doc->charset = charset ? charset : "utf-8";
    if (charset && (strcmp(charset, "windows-1251") == 0 || strcmp(charset, "koi8-r") == 0)) {
        size_t nl;
        char *u = to_utf8(&doc->arena, src, len, charset[0] == 'k', &nl);
        if (u == NULL) return -1;
        src = u;
        len = nl;
    }
    /* a UTF-8 byte order mark */
    if (len >= 3 && (uint8_t)src[0] == 0xEF && (uint8_t)src[1] == 0xBB && (uint8_t)src[2] == 0xBF) {
        src += 3;
        len -= 3;
    }

    parse_run(&b, src, len);
    if (doc->head) {
        for (node_t *n = doc->head->first; n; n = n->next) {
            if (n->tag == T_base) doc->base = node_attr(n, "href");
        }
    }
    return b.oom ? -1 : 0;
}

int html_fragment(doc_t *doc, node_t *parent, const char *src, size_t len)
{
    builder_t b = {doc, parent, 0, parent};
    parse_run(&b, src, len);
    return b.oom ? -1 : 0;
}

static void parse_run(builder_t *bp, const char *src, size_t len)
{
#define b (*bp)
    doc_t *doc = b.doc;
    s_stop = b.stop;
    const char *p = src, *end = src + len, *text = src;
    while (p < end && !b.oom) {
        if (*p != '<') {
            p++;
            continue;
        }
        const char *lt = p;
        if (p + 1 >= end) break;
        char c = p[1];
        if (c == '!' && p + 3 < end && p[2] == '-' && p[3] == '-') {
            add_text(&b, text, (int)(lt - text), 0);
            const char *e = p + 4;
            while (e + 2 < end && !(e[0] == '-' && e[1] == '-' && e[2] == '>')) e++;
            p = e + 3 <= end ? e + 3 : end;
            text = p;
            continue;
        }
        if (c == '!' || c == '?') {
            add_text(&b, text, (int)(lt - text), 0);
            const char *e = memchr(p, '>', (size_t)(end - p));
            p = e ? e + 1 : end;
            text = p;
            continue;
        }
        int closing = (c == '/');
        const char *q = p + 1 + closing;
        if (q >= end || !((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z'))) {
            p++; /* a lone '<' is text */
            continue;
        }
        add_text(&b, text, (int)(lt - text), 0);
        const char *ns = q;
        while (q < end && is_name(*q)) q++;
        size_t nl = (size_t)(q - ns);
        char lname[32];
        size_t ll = nl < sizeof lname - 1 ? nl : sizeof lname - 1;
        for (size_t i = 0; i < ll; i++) {
            char ch = ns[i];
            lname[i] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch;
        }
        lname[ll] = 0;
        int tag = tag_lookup(lname, ll);

        node_t *el = NULL;
        if (!closing) {
            el = new_node(&b, N_ELEM);
            if (el == NULL) break;
            el->tag = (uint16_t)tag;
            el->name = tag ? tag_name(tag) : arena_strndup(&doc->arena, lname, ll);
        }
        /* attributes */
        attr_t **tail = el ? &el->attrs : NULL;
        int self_close = 0;
        while (q < end) {
            while (q < end && is_space(*q)) q++;
            if (q >= end) break;
            if (*q == '>') { q++; break; }
            if (*q == '/') { self_close = 1; q++; continue; }
            const char *an = q;
            while (q < end && is_name(*q)) q++;
            if (q == an) { q++; continue; }
            size_t anl = (size_t)(q - an);
            while (q < end && is_space(*q)) q++;
            const char *av = "";
            size_t avl = 0;
            if (q < end && *q == '=') {
                q++;
                while (q < end && is_space(*q)) q++;
                if (q < end && (*q == '"' || *q == '\'')) {
                    char quote = *q++;
                    av = q;
                    while (q < end && *q != quote) q++;
                    avl = (size_t)(q - av);
                    if (q < end) q++;
                } else {
                    av = q;
                    while (q < end && !is_space(*q) && *q != '>') q++;
                    avl = (size_t)(q - av);
                }
            }
            if (el) {
                attr_t *a = (attr_t *)arena_alloc(&doc->arena, sizeof(attr_t));
                char *nm = (char *)arena_alloc(&doc->arena, anl + 1);
                char *val = (char *)arena_alloc(&doc->arena, avl + 1);
                if (!a || !nm || !val) { b.oom = 1; break; }
                for (size_t i = 0; i < anl; i++) {
                    char ch = an[i];
                    nm[i] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch;
                }
                nm[anl] = 0;
                int vl = decode_entities(val, av, (int)avl);
                val[vl] = 0;
                a->name = nm;
                a->value = val;
                a->next = NULL;
                *tail = a;
                tail = &a->next;
            }
        }
        p = q;
        text = p;
        if (closing) {
            end_tag(&b, tag, lname, ll);
            continue;
        }
        start_tag(&b, el);
        if (tag == T_title && !doc->title) {
            /* filled in below from the raw text */
        }
        if (raw_text(tag) && !self_close) {
            /* everything up to </tag> is text, not markup */
            const char *e = p;
            for (;;) {
                const char *lt2 = memchr(e, '<', (size_t)(end - e));
                if (lt2 == NULL) { e = end; break; }
                if (lt2 + 2 + ll <= end && lt2[1] == '/' && ci_eq(lt2 + 2, lname, ll)) {
                    e = lt2;
                    break;
                }
                e = lt2 + 1;
            }
            if (tag == T_title || tag == T_textarea) {
                add_text(&b, p, (int)(e - p), 0);
                if (tag == T_title && !doc->title && el->first) doc->title = el->first->text;
            } else {
                add_text(&b, p, (int)(e - p), 1);
            }
            b.cur = el->parent;
            const char *gt = e < end ? memchr(e, '>', (size_t)(end - e)) : NULL;
            p = gt ? gt + 1 : end;
            text = p;
        } else if (self_close && b.cur == el && tag == T_OTHER) {
            b.cur = el->parent; /* <foo/> in svg and the like */
        }
    }
    if (!b.oom) add_text(&b, text, (int)(end - text), 0);
    s_stop = NULL;
#undef b
}

void html_free(doc_t *doc)
{
    arena_free(&doc->arena);
    memset(doc, 0, sizeof *doc);
}

const char *node_attr(const node_t *n, const char *name)
{
    if (n == NULL || n->type != N_ELEM) return NULL;
    for (attr_t *a = n->attrs; a; a = a->next) {
        if (strcmp(a->name, name) == 0) return a->value;
    }
    return NULL;
}
