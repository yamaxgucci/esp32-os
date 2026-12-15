/*
 * ArgonOS browser - the document: a lenient HTML parser and its tree.
 *
 * Not the HTML5 tree-construction algorithm: the cases that matter for
 * reading (implied ends of p/li/td/tr/option, void elements, raw text,
 * entities, stray end tags) and nothing that only matters for validators.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_HTML_H
#define BROWSER_HTML_H

#include <stddef.h>
#include <stdint.h>

/* Every allocation of a page comes from its arena and goes with it. */
typedef struct arena_chunk arena_chunk_t;
typedef struct {
    arena_chunk_t *head;
    size_t used, total;
} arena_t;

void *arena_alloc(arena_t *a, size_t n);
char *arena_strndup(arena_t *a, const char *s, size_t n);
void arena_free(arena_t *a);

/* Known elements.  Anything else is T_OTHER with its name kept. */
#define TAGS(X)                                                              \
    X(html) X(head) X(body) X(title) X(meta) X(link) X(style) X(script)      \
    X(noscript) X(template) X(base)                                          \
    X(div) X(span) X(p) X(a) X(img) X(picture) X(source) X(svg) X(br) X(hr)  \
    X(h1) X(h2) X(h3) X(h4) X(h5) X(h6) X(ul) X(ol) X(li) X(dl) X(dt) X(dd)  \
    X(table) X(thead) X(tbody) X(tfoot) X(tr) X(td) X(th) X(caption)         \
    X(colgroup) X(col)                                                       \
    X(form) X(input) X(button) X(select) X(option) X(optgroup) X(textarea)   \
    X(label) X(fieldset) X(legend)                                           \
    X(iframe) X(video) X(audio) X(canvas) X(object) X(embed) X(track)        \
    X(header) X(footer) X(nav) X(main) X(article) X(section) X(aside)        \
    X(figure) X(figcaption) X(blockquote) X(pre) X(code) X(kbd) X(samp)      \
    X(em) X(strong) X(b) X(i) X(u) X(s) X(strike) X(del) X(ins) X(small)     \
    X(big) X(sup) X(sub) X(mark) X(time) X(abbr) X(cite) X(q) X(var) X(dfn)  \
    X(details) X(summary) X(center) X(font) X(wbr) X(address) X(menu)        \
    X(area) X(map) X(param) X(dialog) X(output) X(progress) X(meter)         \
    X(frame) X(frameset) X(noframes) X(math) X(tt) X(nobr) X(hgroup)

typedef enum {
    T_OTHER = 0,
#define X(n) T_##n,
    TAGS(X)
#undef X
    T__COUNT
} tag_t;

enum { N_DOC, N_ELEM, N_TEXT };

typedef struct attr {
    struct attr *next;
    const char *name;   /* lower case */
    const char *value;  /* entities decoded; "" for a bare attribute */
} attr_t;

struct style;
struct box;

typedef struct node {
    uint8_t type;
    uint16_t tag;
    const char *name;   /* lower case element name */
    struct node *parent, *first, *last, *next, *prev;
    attr_t *attrs;
    char *text;         /* text node: UTF-8, entities decoded */
    int text_len;
    struct style *style;
    void *user;         /* the script engine's wrapper, when there is one */
    int16_t meas_avail, meas_w; /* layout: last shrink-to-fit measurement */
    uint16_t meas_gen;  /* ...valid in the layout of this number */
    uint16_t lgen;      /* layout number the box below is from */
    int16_t lx, lw;     /* the element's box on the page, device px */
    int32_t ly, lh;
} node_t;

typedef struct {
    arena_t arena;
    node_t *root;       /* N_DOC */
    node_t *html, *head, *body;
    const char *title;
    const char *base;   /* <base href>, if any */
    const char *charset;
    int elements;
} doc_t;

/* Parse a whole document.  `src` is converted to UTF-8 first when the
 * charset (from the HTTP header, or NULL to look for a meta tag) says
 * windows-1251 or koi8-r.  Returns 0, or -1 when out of memory. */
int html_parse(doc_t *doc, const char *src, size_t len, const char *charset);
void html_free(doc_t *doc);
/* Parse markup as the children of `parent` (innerHTML): end tags never close
 * past it.  UTF-8 only.  Returns 0, or -1 when out of memory. */
int html_fragment(doc_t *doc, node_t *parent, const char *src, size_t len);

const char *node_attr(const node_t *n, const char *name);
const char *tag_name(int tag);
int tag_lookup(const char *name, size_t len);

/* Decode one UTF-8 code point; advances *p.  Invalid bytes read as
 * themselves in Latin-1, so nothing is ever lost. */
uint32_t utf8_next(const char **p, const char *end);
int utf8_put(char *out, uint32_t cp);

#endif
