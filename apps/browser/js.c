/*
 * ArgonOS browser - the page's scripts.  See js.h.
 *
 * The split: C keeps the tree and does what has to touch it (walk, create,
 * insert, attributes, markup in and out, selectors, boxes); dom.js, compiled
 * into the engine first, builds the DOM a page expects on top of that - the
 * Node/Element classes, events, timers, fetch, XMLHttpRequest, storage,
 * IntersectionObserver.  Every wrapper of a node is kept alive for the life
 * of the page, so a script's listeners and expandos on an element stay, and
 * `a === b` holds for the same node.
 *
 * What a page gets is what a reader needs: scripts that show content when it
 * is scrolled to, or fetch it, or build it.  Not: modules (a page that only
 * has those keeps its HTML), workers, canvas, layout-exact geometry.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "js.h"
#include "br.h"
#include "quickjs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dom_js.h"     /* k_dom_js: dom.js as a string (build.py makes it) */

#ifndef JS_MEM_LIMIT
#define JS_MEM_LIMIT (2048u * 1024u)
#endif
#ifndef JS_STACK_LIMIT
#define JS_STACK_LIMIT (192u * 1024u)
#endif
#define MAX_REQ 96
#define MAX_LOG_LINES 60
#define CSS_PX(d) ((int)(((long)(d) * 8 + (d >= 0 ? 5 : -5)) / 11))   /* device -> CSS px */
#define DEV_PX(c) ((int32_t)(((long)(c) * 11 + 4) / 8))

enum { S_WAIT, S_READY, S_DONE };

typedef struct script {
    struct script *next;
    node_t *node;
    int req;            /* request id; 0 inline */
    char *src;          /* br_malloc'd text */
    size_t len;
    int state;
    int failed;
    int dynamic;        /* inserted by a script: runs when ready, fires load */
    char name[96];      /* for messages */
} script_t;

typedef struct {
    int id, kind;
    int state;          /* 0 waiting to be taken, 1 taken, 2 answered, 3 done */
    int status;
    char *url;
    char *body;
    size_t len;
    script_t *script;
} req_t;

struct js_page {
    JSRuntime *rt;
    JSContext *ctx;
    doc_t *doc;
    css_ctx_t *css;
    char url[URL_MAX];
    int vw, vh;
    int32_t scroll, page_h;
    uint16_t gen;
    uint64_t deadline;
    JSValue keep;
    uint32_t nkeep;
    JSValue proto_doc, proto_text, proto_elem, proto_frag, by_tag;
    JSValue fn_tick, fn_deliver, fn_loaded, fn_script_done, fn_click;
    script_t *scripts, **stail;     /* the parser's, in document order */
    script_t *dyn;                  /* inserted later */
    req_t reqs[MAX_REQ];
    int nreq, next_id;
    int dirty;
    int dcl_done;
    int laid_out, scrolled;
    int32_t scroll_req;
    char *nav;
    node_t *current;
    arena_t tmp;
    js_stats_t st;
    int log_lines;
    /* nodes the engine has already dealt with (script run, sheet added) */
    const node_t **seen;
    int nseen, seen_cap;
};

static js_page_t *P;         /* one page at a time */
static size_t s_mem_limit = JS_MEM_LIMIT;

void js_set_mem_limit(size_t bytes) { s_mem_limit = bytes ? bytes : JS_MEM_LIMIT; }
static JSClassID s_node_class;

static uint64_t now_ms(void) { return br_now_us() / 1000u; }

/* ---- memory -------------------------------------------------------------- */

static void *m_calloc(void *o, size_t c, size_t s)
{
    (void)o;
    void *p = br_malloc(c * s);
    if (p) memset(p, 0, c * s);
    return p;
}
static void *m_malloc(void *o, size_t n) { (void)o; return br_malloc(n); }
static void m_free(void *o, void *p) { (void)o; br_free(p); }
static void *m_realloc(void *o, void *p, size_t n) { (void)o; return br_realloc(p, n); }
static size_t m_usable(const void *p) { return br_usable(p); }
static const JSMallocFunctions k_mf = {m_calloc, m_malloc, m_free, m_realloc, m_usable};

static int interrupt(JSContext *ctx, void *opaque)
{
    (void)ctx;
    (void)opaque;
    return P && P->deadline && br_now_us() > P->deadline;
}

/* ---- the seen set -------------------------------------------------------- */

static int seen(const node_t *n)
{
    for (int i = 0; i < P->nseen; i++)
        if (P->seen[i] == n) return 1;
    return 0;
}

static void mark_seen(const node_t *n)
{
    if (P->nseen == P->seen_cap) {
        int nc = P->seen_cap ? P->seen_cap * 2 : 64;
        const node_t **v = (const node_t **)br_realloc(P->seen, (size_t)nc * sizeof(*v));
        if (!v) return;
        P->seen = v;
        P->seen_cap = nc;
    }
    P->seen[P->nseen++] = n;
}

/* ---- messages ------------------------------------------------------------ */

static void say(const char *fmt, const char *a, const char *b)
{
    if (P->log_lines >= MAX_LOG_LINES) return;
    if (++P->log_lines == MAX_LOG_LINES) { br_log("js: (more messages not shown)\n"); return; }
    br_log(fmt, a, b);
}

static void report_exception(const char *where)
{
    JSContext *ctx = P->ctx;
    JSValue e = JS_GetException(ctx);
    /* a null thrown: the engine ran out of memory while raising the error */
    const char *msg = JS_IsNull(e) ? NULL : JS_ToCString(ctx, e);
    if (JS_IsNull(e)) { say("js: %s: %s\n", where, "out of memory"); JS_FreeValue(ctx, e); return; }
    JSValue stack = JS_GetPropertyStr(ctx, e, "stack");
    const char *st = JS_IsString(stack) ? JS_ToCString(ctx, stack) : NULL;
    char line[200];
    snprintf(line, sizeof line, "%s%s%.120s", msg ? msg : "?", st ? " @ " : "", st ? st : "");
    for (char *c = line; *c; c++) if (*c == '\n') { *c = 0; break; }
    say("js: %s: %s\n", where, line);
    if (st) JS_FreeCString(ctx, st);
    if (msg) JS_FreeCString(ctx, msg);
    JS_FreeValue(ctx, stack);
    JS_FreeValue(ctx, e);
}

static void run_jobs(void)
{
    JSContext *c;
    for (int i = 0; i < 10000; i++) {
        int r = JS_ExecutePendingJob(P->rt, &c);
        if (r == 0) break;
        if (r < 0) report_exception("promise job");
        if (P->deadline && br_now_us() > P->deadline) break;
    }
}

/* Call fn(args...) and say so if it threw; returns the result (to free). */
static JSValue call(JSValueConst fn, int argc, JSValueConst *argv, const char *where)
{
    JSValue r = JS_Call(P->ctx, fn, JS_UNDEFINED, argc, argv);
    if (JS_IsException(r)) report_exception(where);
    run_jobs();
    return r;
}

/* ---- wrappers ------------------------------------------------------------ */

static void node_finalizer(JSRuntime *rt, JSValueConst v)
{
    (void)rt;
    node_t *n = (node_t *)JS_GetOpaque(v, s_node_class);
    if (n) n->user = NULL;
}

static JSValue wrap(node_t *n)
{
    JSContext *ctx = P->ctx;
    if (!n) return JS_NULL;
    if (n->user) return JS_DupValue(ctx, JS_MKPTR(JS_TAG_OBJECT, n->user));
    JSValue proto = P->proto_elem;
    JSValue byname = JS_UNDEFINED;
    if (n->type == N_DOC) proto = P->proto_doc;
    else if (n->type == N_TEXT) proto = P->proto_text;
    else if (n->name && n->name[0] == '#') proto = P->proto_frag;
    else if (n->name) {
        byname = JS_GetPropertyStr(ctx, P->by_tag, n->name);
        if (JS_IsObject(byname)) proto = byname;
    }
    JSValue o = JS_NewObjectProtoClass(ctx, proto, s_node_class);
    JS_FreeValue(ctx, byname);
    if (JS_IsException(o)) return o;
    JS_SetOpaque(o, n);
    n->user = JS_VALUE_GET_PTR(o);
    JS_SetPropertyUint32(ctx, P->keep, P->nkeep++, JS_DupValue(ctx, o));
    return o;
}

static node_t *unwrap(JSValueConst v)
{
    return (node_t *)JS_GetOpaque(v, s_node_class);
}

static node_t *arg_node(JSContext *ctx, JSValueConst v)
{
    (void)ctx;
    return unwrap(v);
}

static JSValue str(const char *s)
{
    return s ? JS_NewString(P->ctx, s) : JS_NULL;
}

/* ---- the tree ------------------------------------------------------------ */

static int connected(const node_t *n)
{
    while (n && n->parent) n = n->parent;
    return n == P->doc->root;
}

static void touch(const node_t *n)
{
    if (connected(n)) P->dirty |= JS_DIRTY_LAYOUT;
}

static node_t *new_node(int type, const char *name)
{
    node_t *n = (node_t *)arena_alloc(&P->doc->arena, sizeof(node_t));
    if (!n) return NULL;
    memset(n, 0, sizeof *n);
    n->type = (uint8_t)type;
    if (name) {
        size_t l = strlen(name);
        char low[64];
        if (l >= sizeof low) l = sizeof low - 1;
        for (size_t i = 0; i < l; i++) {
            char c = name[i];
            low[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
        }
        low[l] = 0;
        int t = tag_lookup(low, l);
        n->tag = (uint16_t)t;
        n->name = t ? tag_name(t) : arena_strndup(&P->doc->arena, low, l);
    }
    return n;
}

static void detach(node_t *c)
{
    node_t *p = c->parent;
    if (!p) return;
#ifdef JS_TRACE
    if (p == P->doc->body && c->type == N_ELEM) {
        const char *cl = node_attr(c, "class");
        say("js: TRACE detach <%s> from body (%s)\n", c->name, cl ? cl : "");
    }
#endif
    touch(p);
    if (c->prev) c->prev->next = c->next;
    else p->first = c->next;
    if (c->next) c->next->prev = c->prev;
    else p->last = c->prev;
    c->parent = c->prev = c->next = NULL;
}

#ifdef JS_TRACE
static void check_list(node_t *p, const char *where)
{
    node_t *prev = NULL;
    int n = 0;
    for (node_t *c = p->first; c; c = c->next, n++) {
        if (c->prev != prev || c->parent != p) {
            say("js: TRACE broken list under <%s> after %s\n", p->name ? p->name : "#", where);
            return;
        }
        prev = c;
    }
    if (p->last != prev) say("js: TRACE wrong last under <%s> after %s\n", p->name ? p->name : "#", where);
}
#endif

static void link_before(node_t *parent, node_t *c, node_t *ref)
{
    c->parent = parent;
    if (ref && ref->parent == parent) {
        c->next = ref;
        c->prev = ref->prev;
        if (ref->prev) ref->prev->next = c;
        else parent->first = c;
        ref->prev = c;
    } else {
        c->prev = parent->last;
        c->next = NULL;
        if (parent->last) parent->last->next = c;
        else parent->first = c;
        parent->last = c;
    }
}

/* document order, under (not including) root */
static node_t *next_in(node_t *k, node_t *root)
{
    if (k->first) return k->first;
    while (k && k != root && !k->next) k = k->parent;
    return (!k || k == root) ? NULL : k->next;
}

static void adopt_new(node_t *n);
static void mark_seen(const node_t *n);

/* scripts that came in as markup (innerHTML, a clone) never run */
static void scripts_inert(node_t *root)
{
    for (node_t *k = root->first; k; k = next_in(k, root))
        if (k->type == N_ELEM && k->tag == T_script) mark_seen(k);
}

static int is_frag(const node_t *n) { return n->type == N_ELEM && n->name && n->name[0] == '#'; }

static void insert(node_t *parent, node_t *c, node_t *ref)
{
    if (c == parent || c == ref) return;
    for (node_t *a = parent; a; a = a->parent) if (a == c) return;   /* a cycle */
    if (is_frag(c)) {
        while (c->first) {
            node_t *k = c->first;
            detach(k);
            link_before(parent, k, ref);
            if (connected(parent)) adopt_new(k);
        }
        touch(parent);
        return;
    }
    detach(c);
    link_before(parent, c, ref);
#ifdef JS_TRACE
    check_list(parent, "insert");
#endif
    touch(parent);
    if (connected(parent)) adopt_new(c);
}

static char *dup_text(const char *s, size_t n)
{
    return arena_strndup(&P->doc->arena, s, n);
}

static attr_t *find_attr(node_t *n, const char *name)
{
    for (attr_t *a = n->attrs; a; a = a->next)
        if (strcmp(a->name, name) == 0) return a;
    return NULL;
}

static void set_attr(node_t *n, const char *name, const char *value)
{
    char low[64];
    size_t l = strlen(name);
    if (l >= sizeof low) l = sizeof low - 1;
    for (size_t i = 0; i < l; i++) {
        char c = name[i];
        low[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    low[l] = 0;
    attr_t *a = find_attr(n, low);
    if (a && strcmp(a->value, value) == 0) return;
    char *v = dup_text(value, strlen(value));
    if (!v) return;
    if (a) {
        a->value = v;
    } else {
        a = (attr_t *)arena_alloc(&P->doc->arena, sizeof(attr_t));
        char *nm = dup_text(low, l);
        if (!a || !nm) return;
        a->name = nm;
        a->value = v;
        a->next = NULL;
        attr_t **t = &n->attrs;
        while (*t) t = &(*t)->next;
        *t = a;
    }
    touch(n);
    if (n->tag == T_script && strcmp(low, "src") == 0 && connected(n)) adopt_new(n);
}

/* ---- scripts and sheets arriving --------------------------------------- */

static int is_js_type(const node_t *n)
{
    const char *t = node_attr(n, "type");
    if (!t || !*t) return 1;
    return strstr(t, "javascript") != NULL || strstr(t, "ecmascript") != NULL ||
           strcmp(t, "text/jscript") == 0;
}

static const char *const k_block[] = {
    "googletagmanager.", "google-analytics.", "googlesyndication.", "doubleclick.",
    "googleadservices.", "adservice.google", "mc.yandex.", "an.yandex.", "yastatic.net/partner",
    "ads.", "adfox", "top-fwz1.mail.ru", "counter.yadro.ru", "facebook.net", "connect.facebook",
    "hotjar.", "criteo.", "scorecardresearch.", "quantserve.", "taboola.", "outbrain.",
    "amazon-adsystem.", "adriver.", "mediametrics.", "smi2.", "relap.", "tns-counter",
    "sentry", "newrelic", "segment.", "mixpanel", "clarity.ms", "vk.com/rtrg", "yandex.ru/ads",
    "yandex.ru/metrika", "/metrika/", "prebid", "pubmatic", "rubiconproject", "adsrvr",
    "cookielaw.", "onetrust.", "cookiebot", "consent", "ssp.rambler", "top100.", "id.sber.ru",
    "rambler.ru/magic", "capirs", "unity-id-sdk", "yandex.ru/ads", "adsbygoogle", "ad.mail.ru",
    "rs.mail.ru", "privacy-cs.mail.ru", "tag.rutarget", "otm-r.com", "bidswitch", "mytarget",
    "recaptcha", "hcaptcha", "turnstile", "gstatic.com/recaptcha", "pagead", "admitad",
    "dzen.ru/widget", "zen.yandex", "widget.sparrow", "push", "/gtag/", "fbevents", "firebase", "skcrtxr", "adhigh", "betweendigital", "adsniper",
    "/analytics/", "metrics.", "stat.", "counter", NULL,
};

static int blocked(const char *url)
{
    for (int i = 0; k_block[i]; i++)
        if (strstr(url, k_block[i])) return 1;
    return 0;
}

static const char *base_url(void)
{
    return P->url;
}

static int resolve(char *out, const char *rel)
{
    if (P->doc->base) {
        char b[URL_MAX];
        if (url_resolve(b, P->url, P->doc->base) == 0) return url_resolve(out, b, rel);
    }
    return url_resolve(out, base_url(), rel);
}

static int add_request(const char *url, int kind, script_t *s)
{
    if (P->nreq == MAX_REQ) {
        /* recycle finished slots */
        int k = 0;
        for (int i = 0; i < P->nreq; i++) {
            if (P->reqs[i].state == 3) { br_free(P->reqs[i].url); continue; }
            P->reqs[k++] = P->reqs[i];
        }
        P->nreq = k;
        if (P->nreq == MAX_REQ) return -1;
    }
    req_t *r = &P->reqs[P->nreq++];
    memset(r, 0, sizeof *r);
    r->id = ++P->next_id;
    r->kind = kind;
    r->script = s;
    size_t l = strlen(url);
    r->url = (char *)br_malloc(l + 1);
    if (!r->url) { P->nreq--; return -1; }
    memcpy(r->url, url, l + 1);
    if (blocked(url)) {
        say("js: blocked %s%s\n", url, "");
        r->state = 2;        /* answered: nothing */
        if (kind == JS_REQ_SCRIPT) P->st.scripts_blocked++;
    }
    return r->id;
}

static script_t *new_script(node_t *n, int dynamic)
{
    script_t *s = (script_t *)br_malloc(sizeof(script_t));
    if (!s) return NULL;
    memset(s, 0, sizeof *s);
    s->node = n;
    s->dynamic = dynamic;
    const char *src = node_attr(n, "src");
    if (src && *src) {
        char u[URL_MAX];
        if (resolve(u, src) != 0) { s->state = S_DONE; s->failed = 1; return s; }
        snprintf(s->name, sizeof s->name, "%s", u);
        s->req = add_request(u, JS_REQ_SCRIPT, s);
        if (s->req < 0) { s->state = S_DONE; s->failed = 1; }
    } else {
        snprintf(s->name, sizeof s->name, "inline script");
        size_t len = 0;
        for (node_t *t = n->first; t; t = t->next) if (t->type == N_TEXT) len += (size_t)t->text_len;
        s->src = (char *)br_malloc(len + 1);
        if (!s->src) { s->state = S_DONE; s->failed = 1; return s; }
        size_t o = 0;
        for (node_t *t = n->first; t; t = t->next) {
            if (t->type != N_TEXT) continue;
            memcpy(s->src + o, t->text, (size_t)t->text_len);
            o += (size_t)t->text_len;
        }
        s->src[o] = 0;
        s->len = o;
        s->state = S_READY;
    }
    return s;
}

/* A script element the engine has not met: run it (unless it is a module or
 * data), once. */
static void consider_script(node_t *n, int dynamic)
{
    if (seen(n)) return;
    const char *type = node_attr(n, "type");
    if (type && strcmp(type, "module") == 0) {
        mark_seen(n);
        P->st.scripts_skipped++;
        return;
    }
    if (!is_js_type(n)) { mark_seen(n); return; }
    if (dynamic && !(node_attr(n, "src") || n->first)) return;  /* empty yet: wait */
    mark_seen(n);
    script_t *s = new_script(n, dynamic);
    if (!s) return;
    if (dynamic) {
        s->next = P->dyn;
        P->dyn = s;
    } else {
        *P->stail = s;
        P->stail = &s->next;
    }
}

static void consider_style(node_t *n)
{
    if (n->tag == T_style) {
        if (seen(n) || !n->first) return;
        mark_seen(n);
        for (node_t *t = n->first; t; t = t->next) {
            if (t->type == N_TEXT && t->text_len)
                css_add_sheet(P->css, &P->doc->arena, t->text, (size_t)t->text_len);
        }
        P->dirty |= JS_DIRTY_SHEETS | JS_DIRTY_LAYOUT;
    } else if (n->tag == T_link) {
        const char *rel = node_attr(n, "rel"), *href = node_attr(n, "href");
        if (!rel || !href || !strstr(rel, "stylesheet") || seen(n)) return;
        mark_seen(n);
        char u[URL_MAX];
        if (resolve(u, href) == 0) add_request(u, JS_REQ_STYLE, NULL);
    }
}

/* A subtree just put into the document. */
static void adopt_new(node_t *n)
{
    if (n->type != N_ELEM) return;
    if (n->tag == T_script) consider_script(n, 1);
    else if (n->tag == T_style || n->tag == T_link) consider_style(n);
    for (node_t *c = n->first; c; c = c->next) adopt_new(c);
}

/* ---- markup out ---------------------------------------------------------- */

typedef struct {
    char *b;
    size_t n, cap;
} buf_t;

static void put(buf_t *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 1024;
        while (nc < b->n + n + 1) nc *= 2;
        char *nb = (char *)br_realloc(b->b, nc);
        if (!nb) return;
        b->b = nb;
        b->cap = nc;
    }
    memcpy(b->b + b->n, s, n);
    b->n += n;
    b->b[b->n] = 0;
}

static void put_esc(buf_t *b, const char *s, size_t n, int attr)
{
    size_t run = 0;
    for (size_t i = 0; i < n; i++) {
        const char *e = NULL;
        char c = s[i];
        if (c == '&') e = "&amp;";
        else if (c == '<' && !attr) e = "&lt;";
        else if (c == '>' && !attr) e = "&gt;";
        else if (c == '"' && attr) e = "&quot;";
        if (e) {
            put(b, s + run, i - run);
            put(b, e, strlen(e));
            run = i + 1;
        }
    }
    put(b, s + run, n - run);
}

static int is_void_tag(int t)
{
    switch (t) {
    case T_br: case T_hr: case T_img: case T_input: case T_meta: case T_link:
    case T_source: case T_track: case T_wbr: case T_area: case T_base: case T_col:
    case T_embed: case T_param:
        return 1;
    }
    return 0;
}

static void serialize(buf_t *b, const node_t *n, int raw);

static void serialize_children(buf_t *b, const node_t *n)
{
    int raw = n->tag == T_script || n->tag == T_style || n->tag == T_noscript || n->tag == T_template;
    for (const node_t *c = n->first; c; c = c->next) serialize(b, c, raw);
}

static void serialize(buf_t *b, const node_t *n, int raw)
{
    if (n->type == N_TEXT) {
        if (raw) put(b, n->text, (size_t)n->text_len);
        else put_esc(b, n->text, (size_t)n->text_len, 0);
        return;
    }
    if (n->type != N_ELEM || is_frag(n)) { serialize_children(b, n); return; }
    put(b, "<", 1);
    put(b, n->name, strlen(n->name));
    for (const attr_t *a = n->attrs; a; a = a->next) {
        put(b, " ", 1);
        put(b, a->name, strlen(a->name));
        put(b, "=\"", 2);
        put_esc(b, a->value, strlen(a->value), 1);
        put(b, "\"", 1);
    }
    put(b, ">", 1);
    if (is_void_tag(n->tag)) return;
    serialize_children(b, n);
    put(b, "</", 2);
    put(b, n->name, strlen(n->name));
    put(b, ">", 1);
}

static void text_of(buf_t *b, const node_t *n, int inner)
{
    if (n->type == N_TEXT) { put(b, n->text, (size_t)n->text_len); return; }
    if (inner && n->type == N_ELEM) {
        if (n->tag == T_script || n->tag == T_style || n->tag == T_noscript || n->tag == T_template) return;
        if (n->style && n->style->display == D_NONE) return;
        if (n->tag == T_br) { put(b, "\n", 1); return; }
    }
    for (const node_t *c = n->first; c; c = c->next) text_of(b, c, inner);
    if (inner && n->type == N_ELEM && n->style &&
        (n->style->display == D_BLOCK || n->style->display == D_LIST_ITEM)) put(b, "\n", 1);
}

/* ---- natives ------------------------------------------------------------- */

#define NATIVE(name) static JSValue name(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
#define ARG(i) (argc > (i) ? argv[i] : JS_UNDEFINED)
#define UNUSED (void)this_val; (void)argc

NATIVE(n_document) { UNUSED; (void)argv; (void)ctx; return wrap(P->doc->root); }
NATIVE(n_parent) { UNUSED; node_t *n = arg_node(ctx, ARG(0)); return n ? wrap(n->parent) : JS_NULL; }
NATIVE(n_first) { UNUSED; node_t *n = arg_node(ctx, ARG(0)); return n ? wrap(n->first) : JS_NULL; }
NATIVE(n_last) { UNUSED; node_t *n = arg_node(ctx, ARG(0)); return n ? wrap(n->last) : JS_NULL; }
NATIVE(n_next) { UNUSED; node_t *n = arg_node(ctx, ARG(0)); return n ? wrap(n->next) : JS_NULL; }
NATIVE(n_prev) { UNUSED; node_t *n = arg_node(ctx, ARG(0)); return n ? wrap(n->prev) : JS_NULL; }

NATIVE(n_kind)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, n->type == N_DOC ? 9 : n->type == N_TEXT ? 3 : is_frag(n) ? 11 : 1);
}

NATIVE(n_tag)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    return n && n->name ? str(n->name) : JS_NULL;
}

NATIVE(n_get_attr)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n || n->type != N_ELEM) return JS_NULL;
    const char *name = JS_ToCString(ctx, ARG(1));
    if (!name) return JS_EXCEPTION;
    char low[64];
    size_t l = strlen(name);
    if (l >= sizeof low) l = sizeof low - 1;
    for (size_t i = 0; i < l; i++) low[i] = (name[i] >= 'A' && name[i] <= 'Z') ? (char)(name[i] + 32) : name[i];
    low[l] = 0;
    JS_FreeCString(ctx, name);
    return str(node_attr(n, low));
}

NATIVE(n_set_attr)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n || n->type != N_ELEM) return JS_UNDEFINED;
    const char *name = JS_ToCString(ctx, ARG(1));
    const char *val = JS_ToCString(ctx, ARG(2));
    if (name && val && *name) set_attr(n, name, val);
    if (name) JS_FreeCString(ctx, name);
    if (val) JS_FreeCString(ctx, val);
    return JS_UNDEFINED;
}

NATIVE(n_remove_attr)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n || n->type != N_ELEM) return JS_UNDEFINED;
    const char *name = JS_ToCString(ctx, ARG(1));
    if (!name) return JS_EXCEPTION;
    char low[64];
    size_t l = strlen(name);
    if (l >= sizeof low) l = sizeof low - 1;
    for (size_t i = 0; i < l; i++) low[i] = (name[i] >= 'A' && name[i] <= 'Z') ? (char)(name[i] + 32) : name[i];
    low[l] = 0;
    JS_FreeCString(ctx, name);
    for (attr_t **a = &n->attrs; *a; a = &(*a)->next) {
        if (strcmp((*a)->name, low) == 0) {
            *a = (*a)->next;
            touch(n);
            break;
        }
    }
    return JS_UNDEFINED;
}

NATIVE(n_attrs)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    JSValue arr = JS_NewArray(ctx);
    if (!n || n->type != N_ELEM) return arr;
    uint32_t i = 0;
    for (attr_t *a = n->attrs; a; a = a->next) {
        JS_SetPropertyUint32(ctx, arr, i++, str(a->name));
        JS_SetPropertyUint32(ctx, arr, i++, str(a->value));
    }
    return arr;
}

NATIVE(n_text)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n || n->type != N_TEXT) return JS_NULL;
    return JS_NewStringLen(ctx, n->text, (size_t)n->text_len);
}

NATIVE(n_set_text)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n) return JS_UNDEFINED;
    size_t l;
    const char *s = JS_ToCStringLen(ctx, &l, ARG(1));
    if (!s) return JS_EXCEPTION;
    if (n->type == N_TEXT) {
        char *t = dup_text(s, l);
        if (t) {
            n->text = t;
            n->text_len = (int)l;
            n->style = NULL;            /* not collapsed yet */
            touch(n);
            if (n->parent && n->parent->tag == T_style && connected(n)) {
                css_add_sheet(P->css, &P->doc->arena, t, l);
                P->dirty |= JS_DIRTY_SHEETS;
            }
        }
    } else if (n->type == N_ELEM) {
        /* textContent = s: the children go, one text node comes */
#ifdef JS_TRACE
        say("js: TRACE textContent on <%s> (%.60s)\n", n->name ? n->name : "#", s);
#endif
        while (n->first) detach(n->first);
        if (l) {
            node_t *t = new_node(N_TEXT, NULL);
            char *tx = dup_text(s, l);
            if (t && tx) {
                t->text = tx;
                t->text_len = (int)l;
                link_before(n, t, NULL);
            }
        }
        touch(n);
        if (connected(n)) {
            if (n->tag == T_style) { mark_seen(n); if (l) { css_add_sheet(P->css, &P->doc->arena, s, l); P->dirty |= JS_DIRTY_SHEETS; } }
            else if (n->tag == T_script) consider_script(n, 1);
        }
    }
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

NATIVE(n_text_content)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n) return JS_NULL;
    int inner = JS_ToBool(ctx, ARG(1));
    buf_t b = {0};
    text_of(&b, n, inner);
    JSValue r = JS_NewStringLen(ctx, b.b ? b.b : "", b.n);
    br_free(b.b);
    return r;
}

NATIVE(n_create)
{
    UNUSED;
    const char *name = JS_ToCString(ctx, ARG(0));
    if (!name) return JS_EXCEPTION;
    node_t *n = new_node(N_ELEM, name);
    JS_FreeCString(ctx, name);
    return n ? wrap(n) : JS_ThrowOutOfMemory(ctx);
}

NATIVE(n_create_text)
{
    UNUSED;
    size_t l;
    const char *s = JS_ToCStringLen(ctx, &l, ARG(0));
    if (!s) return JS_EXCEPTION;
    node_t *n = new_node(N_TEXT, NULL);
    char *t = dup_text(s, l);
    JS_FreeCString(ctx, s);
    if (!n || !t) return JS_ThrowOutOfMemory(ctx);
    n->text = t;
    n->text_len = (int)l;
    return wrap(n);
}

NATIVE(n_create_frag)
{
    UNUSED;
    (void)argv;
    node_t *n = new_node(N_ELEM, NULL);
    if (!n) return JS_ThrowOutOfMemory(ctx);
    n->name = "#document-fragment";
    return wrap(n);
}

NATIVE(n_insert)
{
    UNUSED;
    node_t *parent = arg_node(ctx, ARG(0)), *c = arg_node(ctx, ARG(1)), *ref = arg_node(ctx, ARG(2));
    if (!parent || !c || c->type == N_DOC) return JS_ThrowTypeError(ctx, "insert: not a node");
    if (parent->type == N_TEXT) return JS_ThrowTypeError(ctx, "insert into a text node");
    insert(parent, c, ref);
    return JS_DupValue(ctx, ARG(1));
}

NATIVE(n_remove)
{
    UNUSED;
    node_t *c = arg_node(ctx, ARG(0));
    if (c) detach(c);
    return JS_UNDEFINED;
}

NATIVE(n_set_html)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n || n->type == N_TEXT) return JS_UNDEFINED;
    size_t l;
    const char *s = JS_ToCStringLen(ctx, &l, ARG(1));
    if (!s) return JS_EXCEPTION;
#ifdef JS_TRACE
    say("js: TRACE innerHTML on <%s> (%.60s)\n", n->name ? n->name : "#", s);
#endif
    while (n->first) detach(n->first);
    /* innerHTML puts scripts in without running them; sheets do apply */
    node_t *f = new_node(N_ELEM, NULL);
    if (f) {
        f->name = "#document-fragment";
        if (html_fragment(P->doc, f, s, l) == 0) {
            scripts_inert(f);
            insert(n, f, NULL);
        }
    }
    JS_FreeCString(ctx, s);
    touch(n);
    return JS_UNDEFINED;
}

NATIVE(n_html)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (!n) return JS_NULL;
    int outer = JS_ToBool(ctx, ARG(1));
    buf_t b = {0};
    if (outer) serialize(&b, n, 0);
    else serialize_children(&b, n);
    JSValue r = JS_NewStringLen(ctx, b.b ? b.b : "", b.n);
    br_free(b.b);
    return r;
}

/* Parse HTML into a fragment, and run its scripts (document.write,
 * insertAdjacentHTML does not run them - flag 0). */
NATIVE(n_parse_frag)
{
    UNUSED;
    size_t l;
    const char *s = JS_ToCStringLen(ctx, &l, ARG(0));
    if (!s) return JS_EXCEPTION;
    int run = JS_ToBool(ctx, ARG(1));
    node_t *f = new_node(N_ELEM, NULL);
    if (!f) { JS_FreeCString(ctx, s); return JS_ThrowOutOfMemory(ctx); }
    f->name = "#document-fragment";
    html_fragment(P->doc, f, s, l);
    JS_FreeCString(ctx, s);
    if (!run) scripts_inert(f);
    return wrap(f);
}

static css_sel_t *parse_sel(JSContext *ctx, JSValueConst v, int *bad)
{
    size_t l;
    const char *s = JS_ToCStringLen(ctx, &l, v);
    *bad = 0;
    if (!s) { *bad = 1; return NULL; }
    css_sel_t *sel = css_sel_parse(&P->tmp, s, l);
    JS_FreeCString(ctx, s);
    if (!sel) *bad = 1;
    return sel;
}

static JSValue bad_selector(JSContext *ctx, JSValueConst v)
{
    const char *s = JS_ToCString(ctx, v);
    JSValue e = JS_ThrowSyntaxError(ctx, "'%s' is not a valid selector", s ? s : "?");
    if (s) JS_FreeCString(ctx, s);
    arena_free(&P->tmp);
    return e;
}


NATIVE(n_matches)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    int bad;
    css_sel_t *sel = parse_sel(ctx, ARG(1), &bad);
    if (bad) return bad_selector(ctx, ARG(1));
    int m = css_sel_match(sel, n);
    arena_free(&P->tmp);
    return JS_NewBool(ctx, m);
}

NATIVE(n_query)
{
    UNUSED;
    node_t *root = arg_node(ctx, ARG(0));
    int all = JS_ToBool(ctx, ARG(2));
    if (!root) return all ? JS_NewArray(ctx) : JS_NULL;
    int bad;
    css_sel_t *sel = parse_sel(ctx, ARG(1), &bad);
    if (bad) return bad_selector(ctx, ARG(1));
    JSValue arr = all ? JS_NewArray(ctx) : JS_NULL;
    uint32_t i = 0;
    for (node_t *k = root->first ? root->first : NULL; k; k = next_in(k, root)) {
        if (k->type == N_ELEM && css_sel_match(sel, k)) {
            if (!all) { arr = wrap(k); break; }
            JS_SetPropertyUint32(ctx, arr, i++, wrap(k));
        }
    }
    arena_free(&P->tmp);
    return arr;
}

NATIVE(n_by_id)
{
    UNUSED;
    const char *id = JS_ToCString(ctx, ARG(0));
    if (!id) return JS_EXCEPTION;
    node_t *root = P->doc->root, *found = NULL;
    for (node_t *k = root->first; k; k = next_in(k, root)) {
        if (k->type == N_ELEM) {
            const char *v = node_attr(k, "id");
            if (v && strcmp(v, id) == 0) { found = k; break; }
        }
    }
    JS_FreeCString(ctx, id);
    return wrap(found);
}

/* by tag ("*" all) or class names, under root */
NATIVE(n_by_tag_class)
{
    UNUSED;
    node_t *root = arg_node(ctx, ARG(0));
    const char *what = JS_ToCString(ctx, ARG(1));
    int cls = JS_ToBool(ctx, ARG(2));
    JSValue arr = JS_NewArray(ctx);
    if (!root || !what) { if (what) JS_FreeCString(ctx, what); return arr; }
    char low[64];
    size_t wl = strlen(what);
    if (wl >= sizeof low) wl = sizeof low - 1;
    for (size_t i = 0; i < wl; i++) low[i] = (!cls && what[i] >= 'A' && what[i] <= 'Z') ? (char)(what[i] + 32) : what[i];
    low[wl] = 0;
    uint32_t i = 0;
    for (node_t *k = root->first; k; k = next_in(k, root)) {
        if (k->type != N_ELEM || is_frag(k)) continue;
        int ok;
        if (!cls) {
            ok = (low[0] == '*' && !low[1]) || (k->name && strcmp(k->name, low) == 0);
        } else {
            /* every class in `what` */
            const char *v = node_attr(k, "class");
            ok = v != NULL;
            for (const char *p = low; ok && *p;) {
                while (*p == ' ') p++;
                const char *s = p;
                while (*p && *p != ' ') p++;
                if (p == s) break;
                size_t cl = (size_t)(p - s);
                int has = 0;
                for (const char *q = v; *q;) {
                    while (*q == ' ' || *q == '\t' || *q == '\n') q++;
                    const char *t = q;
                    while (*q && *q != ' ' && *q != '\t' && *q != '\n') q++;
                    if ((size_t)(q - t) == cl && memcmp(t, s, cl) == 0) { has = 1; break; }
                }
                ok = has;
            }
        }
        if (ok) JS_SetPropertyUint32(ctx, arr, i++, wrap(k));
    }
    JS_FreeCString(ctx, what);
    return arr;
}

/* [x, y, w, h] in CSS px on the page; null when it is not laid out */
NATIVE(n_rect)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    if (n && n->type == N_TEXT) n = n->parent;
    if (!n || n->type != N_ELEM || n->lgen != P->gen || !connected(n)) return JS_NULL;
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, CSS_PX(n->lx)));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, CSS_PX(n->ly)));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, CSS_PX(n->lw)));
    JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, CSS_PX(n->lh)));
    return a;
}

static const char *const k_display[] = {
    "inline", "block", "none", "inline-block", "list-item", "table", "table-row",
    "table-cell", "flex", "grid", "contents",
};

/* what getComputedStyle can honestly say */
NATIVE(n_computed)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    JSValue o = JS_NewObject(ctx);
    if (!n || n->type != N_ELEM) return o;
    const style_t *st = n->style;
    int hidden_above = 0;
    for (node_t *a = n->parent; a && a->type == N_ELEM; a = a->parent)
        if (a->style && a->style->display == D_NONE) hidden_above = 1;
    const char *disp = st && st->display < sizeof k_display / sizeof k_display[0] ? k_display[st->display] : "inline";
    JS_SetPropertyStr(ctx, o, "display", str(disp));
    JS_SetPropertyStr(ctx, o, "visibility", str(st && st->hidden ? "hidden" : "visible"));
    JS_SetPropertyStr(ctx, o, "position", str(!st ? "static" : st->position == POS_FIXED ? "fixed" :
                                              st->position == POS_ABSOLUTE ? "absolute" :
                                              st->position == POS_RELATIVE ? "relative" :
                                              st->position == POS_STICKY ? "sticky" : "static"));
    char px[16];
    snprintf(px, sizeof px, "%dpx", st ? CSS_PX(st->font_px) : 16);
    JS_SetPropertyStr(ctx, o, "fontSize", str(px));
    JS_SetPropertyStr(ctx, o, "hiddenAbove", JS_NewBool(ctx, hidden_above));
    return o;
}

NATIVE(n_view)
{
    UNUSED;
    (void)argv;
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, CSS_PX(P->scroll)));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, CSS_PX(P->vw)));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, CSS_PX(P->vh)));
    JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, CSS_PX(P->page_h)));
    return a;
}

NATIVE(n_scroll_to)
{
    UNUSED;
    int32_t y = 0;
    JS_ToInt32(ctx, &y, ARG(0));
    P->scroll_req = DEV_PX(y);
    if (P->scroll_req < 0) P->scroll_req = 0;
    P->dirty |= JS_DIRTY_SCROLL;
    return JS_UNDEFINED;
}

NATIVE(n_log)
{
    UNUSED;
    char line[240];
    size_t o = 0;
    line[0] = 0;
    for (int i = 0; i < argc && o < sizeof line - 2; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (!s) { JS_FreeValue(ctx, JS_GetException(ctx)); continue; }
        o += (size_t)snprintf(line + o, sizeof line - o, "%s%s", i ? " " : "", s);
        JS_FreeCString(ctx, s);
    }
    if (o >= sizeof line) o = sizeof line - 1;
    line[o] = 0;
    say("js: %s%s\n", line, "");
    return JS_UNDEFINED;
}

NATIVE(n_request)
{
    UNUSED;
    const char *u = JS_ToCString(ctx, ARG(0));
    if (!u) return JS_EXCEPTION;
    char abs[URL_MAX];
    int id = -1;
    if (resolve(abs, u) == 0 && (strncmp(abs, "http://", 7) == 0 || strncmp(abs, "https://", 8) == 0))
        id = add_request(abs, JS_REQ_FETCH, NULL);
    JS_FreeCString(ctx, u);
    return JS_NewInt32(ctx, id);
}

NATIVE(n_resolve)
{
    UNUSED;
    const char *u = JS_ToCString(ctx, ARG(0));
    if (!u) return JS_EXCEPTION;
    char abs[URL_MAX];
    JSValue r;
    if (JS_IsString(ARG(1))) {
        const char *b = JS_ToCString(ctx, ARG(1));
        r = (b && url_resolve(abs, b, u) == 0) ? str(abs) : JS_NULL;
        if (b) JS_FreeCString(ctx, b);
    } else {
        r = resolve(abs, u) == 0 ? str(abs) : JS_NULL;
    }
    JS_FreeCString(ctx, u);
    return r;
}

NATIVE(n_navigate)
{
    UNUSED;
    const char *u = JS_ToCString(ctx, ARG(0));
    if (!u) return JS_EXCEPTION;
    char abs[URL_MAX];
    if (resolve(abs, u) == 0 && strncmp(abs, "javascript:", 11) != 0) {
        br_free(P->nav);
        size_t l = strlen(abs);
        P->nav = (char *)br_malloc(l + 1);
        if (P->nav) memcpy(P->nav, abs, l + 1);
    }
    JS_FreeCString(ctx, u);
    return JS_UNDEFINED;
}

NATIVE(n_page_url) { UNUSED; (void)argv; (void)ctx; return str(P->url); }
NATIVE(n_current) { UNUSED; (void)argv; (void)ctx; return wrap(P->current); }
NATIVE(n_now) { UNUSED; (void)argv; return JS_NewFloat64(ctx, (double)br_now_us() / 1000.0); }

NATIVE(n_set_protos)
{
    UNUSED;
    P->proto_doc = JS_DupValue(ctx, ARG(0));
    P->proto_text = JS_DupValue(ctx, ARG(1));
    P->proto_elem = JS_DupValue(ctx, ARG(2));
    P->proto_frag = JS_DupValue(ctx, ARG(3));
    P->by_tag = JS_DupValue(ctx, ARG(4));
    return JS_UNDEFINED;
}

NATIVE(n_set_hooks)
{
    UNUSED;
    P->fn_tick = JS_DupValue(ctx, ARG(0));
    P->fn_deliver = JS_DupValue(ctx, ARG(1));
    P->fn_loaded = JS_DupValue(ctx, ARG(2));
    P->fn_script_done = JS_DupValue(ctx, ARG(3));
    P->fn_click = JS_DupValue(ctx, ARG(4));
    return JS_UNDEFINED;
}

NATIVE(n_contains)
{
    UNUSED;
    node_t *a = arg_node(ctx, ARG(0)), *b = arg_node(ctx, ARG(1));
    for (; b; b = b->parent) if (b == a) return JS_TRUE;
    return JS_FALSE;
}

NATIVE(n_connected) { UNUSED; node_t *n = arg_node(ctx, ARG(0)); return JS_NewBool(ctx, n && connected(n)); }

NATIVE(n_clone)
{
    UNUSED;
    node_t *n = arg_node(ctx, ARG(0));
    int deep = JS_ToBool(ctx, ARG(1));
    if (!n) return JS_NULL;
    /* through markup: simple, and the same rules as innerHTML */
    if (n->type == N_TEXT) {
        node_t *t = new_node(N_TEXT, NULL);
        if (!t) return JS_ThrowOutOfMemory(ctx);
        t->text = dup_text(n->text, (size_t)n->text_len);
        t->text_len = n->text_len;
        return wrap(t);
    }
    node_t *c = new_node(N_ELEM, NULL);
    if (!c) return JS_ThrowOutOfMemory(ctx);
    c->tag = n->tag;
    c->name = n->name;
    attr_t **tail = &c->attrs;
    for (attr_t *a = n->attrs; a; a = a->next) {
        attr_t *na = (attr_t *)arena_alloc(&P->doc->arena, sizeof(attr_t));
        if (!na) break;
        *na = *a;
        na->next = NULL;
        *tail = na;
        tail = &na->next;
    }
    if (deep && n->first) {
        buf_t b = {0};
        serialize_children(&b, n);
        if (b.b) html_fragment(P->doc, c, b.b, b.n);
        br_free(b.b);
        scripts_inert(c);
    }
    return wrap(c);
}

static const JSCFunctionListEntry k_natives[] = {
    JS_CFUNC_DEF("document", 0, n_document),
    JS_CFUNC_DEF("parent", 1, n_parent),
    JS_CFUNC_DEF("first", 1, n_first),
    JS_CFUNC_DEF("last", 1, n_last),
    JS_CFUNC_DEF("next", 1, n_next),
    JS_CFUNC_DEF("prev", 1, n_prev),
    JS_CFUNC_DEF("kind", 1, n_kind),
    JS_CFUNC_DEF("tag", 1, n_tag),
    JS_CFUNC_DEF("getAttr", 2, n_get_attr),
    JS_CFUNC_DEF("setAttr", 3, n_set_attr),
    JS_CFUNC_DEF("removeAttr", 2, n_remove_attr),
    JS_CFUNC_DEF("attrs", 1, n_attrs),
    JS_CFUNC_DEF("text", 1, n_text),
    JS_CFUNC_DEF("setText", 2, n_set_text),
    JS_CFUNC_DEF("textContent", 2, n_text_content),
    JS_CFUNC_DEF("create", 1, n_create),
    JS_CFUNC_DEF("createText", 1, n_create_text),
    JS_CFUNC_DEF("createFrag", 0, n_create_frag),
    JS_CFUNC_DEF("insert", 3, n_insert),
    JS_CFUNC_DEF("remove", 1, n_remove),
    JS_CFUNC_DEF("setHTML", 2, n_set_html),
    JS_CFUNC_DEF("html", 2, n_html),
    JS_CFUNC_DEF("parseFrag", 2, n_parse_frag),
    JS_CFUNC_DEF("matches", 2, n_matches),
    JS_CFUNC_DEF("query", 3, n_query),
    JS_CFUNC_DEF("byId", 1, n_by_id),
    JS_CFUNC_DEF("byTagClass", 3, n_by_tag_class),
    JS_CFUNC_DEF("rect", 1, n_rect),
    JS_CFUNC_DEF("computed", 1, n_computed),
    JS_CFUNC_DEF("view", 0, n_view),
    JS_CFUNC_DEF("scrollTo", 1, n_scroll_to),
    JS_CFUNC_DEF("log", 1, n_log),
    JS_CFUNC_DEF("request", 1, n_request),
    JS_CFUNC_DEF("resolve", 2, n_resolve),
    JS_CFUNC_DEF("navigate", 1, n_navigate),
    JS_CFUNC_DEF("pageUrl", 0, n_page_url),
    JS_CFUNC_DEF("currentScript", 0, n_current),
    JS_CFUNC_DEF("now", 0, n_now),
    JS_CFUNC_DEF("setProtos", 5, n_set_protos),
    JS_CFUNC_DEF("setHooks", 5, n_set_hooks),
    JS_CFUNC_DEF("contains", 2, n_contains),
    JS_CFUNC_DEF("connected", 1, n_connected),
    JS_CFUNC_DEF("clone", 2, n_clone),
};

/* ---- the page ------------------------------------------------------------ */

static void collect_parser_scripts(node_t *n)
{
    for (node_t *c = n->first; c; c = c->next) {
        if (c->type != N_ELEM) continue;
        if (c->tag == T_script) consider_script(c, 0);
        else if (c->tag == T_style || c->tag == T_link) mark_seen(c);   /* the platform has them */
        collect_parser_scripts(c);
    }
}

js_page_t *js_open(doc_t *doc, css_ctx_t *css, const char *url, int vw, int vh)
{
    js_page_t *p = (js_page_t *)br_malloc(sizeof(js_page_t));
    if (!p) return NULL;
    memset(p, 0, sizeof *p);
    P = p;
    p->doc = doc;
    p->css = css;
    p->vw = vw;
    p->vh = vh;
    p->stail = &p->scripts;
    p->keep = p->proto_doc = p->proto_text = p->proto_elem = p->proto_frag = p->by_tag = JS_UNDEFINED;
    p->fn_tick = p->fn_deliver = p->fn_loaded = p->fn_script_done = p->fn_click = JS_UNDEFINED;
    snprintf(p->url, sizeof p->url, "%s", url);
    uint64_t t0 = br_now_us();

    p->rt = JS_NewRuntime2(&k_mf, NULL);
    if (!p->rt) { br_free(p); P = NULL; return NULL; }
    JS_SetMemoryLimit(p->rt, s_mem_limit);
    JS_UpdateStackTop(p->rt);
    JS_SetMaxStackSize(p->rt, JS_STACK_LIMIT);
    JS_SetInterruptHandler(p->rt, interrupt, NULL);
    if (s_node_class == 0) JS_NewClassID(p->rt, &s_node_class);
    JSClassDef cd = {.class_name = "Node", .finalizer = node_finalizer};
    JS_NewClass(p->rt, s_node_class, &cd);
    p->ctx = JS_NewContext(p->rt);
    if (!p->ctx) { JS_FreeRuntime(p->rt); br_free(p); P = NULL; return NULL; }
    JSContext *ctx = p->ctx;
    p->keep = JS_NewArray(ctx);

    JSValue g = JS_GetGlobalObject(ctx);
    JSValue dom = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, dom, k_natives, sizeof k_natives / sizeof k_natives[0]);
    JS_SetPropertyStr(ctx, g, "__dom", dom);
    JS_FreeValue(ctx, g);

    p->deadline = br_now_us() + 5000000u;
    JSValue r = JS_Eval(ctx, k_dom_js, strlen(k_dom_js), "dom.js", JS_EVAL_TYPE_GLOBAL);
    p->deadline = 0;
    if (JS_IsException(r)) {
        report_exception("dom.js");
        js_close(p);
        return NULL;
    }
    JS_FreeValue(ctx, r);
    collect_parser_scripts(doc->root);
    p->st.run_ms += (unsigned)((br_now_us() - t0) / 1000u);
    return p;
}

static void free_script(script_t *s)
{
    br_free(s->src);
    br_free(s);
}

void js_close(js_page_t *p)
{
    if (!p) return;
    P = p;
    JS_UpdateStackTop(p->rt);
    JSContext *ctx = p->ctx;
    if (ctx) {
        JSValue *v[] = {&p->keep, &p->proto_doc, &p->proto_text, &p->proto_elem, &p->proto_frag,
                        &p->by_tag, &p->fn_tick, &p->fn_deliver, &p->fn_loaded,
                        &p->fn_script_done, &p->fn_click};
        for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) JS_FreeValue(ctx, *v[i]);
        JS_FreeContext(ctx);
    }
    if (p->rt) JS_FreeRuntime(p->rt);
    for (script_t *s = p->scripts, *n; s; s = n) { n = s->next; free_script(s); }
    for (script_t *s = p->dyn, *n; s; s = n) { n = s->next; free_script(s); }
    for (int i = 0; i < p->nreq; i++) { br_free(p->reqs[i].url); br_free(p->reqs[i].body); }
    br_free(p->nav);
    br_free(p->seen);
    arena_free(&p->tmp);
    br_free(p);
    P = NULL;
}

int js_request(js_page_t *p, js_req_t *out)
{
    for (int i = 0; i < p->nreq; i++) {
        req_t *r = &p->reqs[i];
        if (r->state != 0) continue;
        r->state = 1;
        out->id = r->id;
        out->kind = r->kind;
        snprintf(out->url, sizeof out->url, "%s", r->url);
        return 1;
    }
    return 0;
}

void js_deliver(js_page_t *p, int id, int status, char *body, size_t len)
{
    for (int i = 0; i < p->nreq; i++) {
        req_t *r = &p->reqs[i];
        if (r->id != id) continue;
        r->state = 2;
        r->status = status;
        r->body = body;
        r->len = len;
        return;
    }
    br_free(body);
}

static void run_script(script_t *s)
{
    JSContext *ctx = P->ctx;
    if (s->failed || !s->src) {
        if (s->dynamic && !JS_IsUndefined(P->fn_script_done)) {
            JSValue a[2] = {wrap(s->node), JS_FALSE};
            JS_FreeValue(ctx, call(P->fn_script_done, 2, a, "script error event"));
            JS_FreeValue(ctx, a[0]);
        }
        s->state = S_DONE;
        return;
    }
    void *buf = JS_NewSourceBuffer(P->rt, s->len);
    if (!buf) { s->failed = 1; s->state = S_DONE; return; }
    memcpy(buf, s->src, s->len);
    br_free(s->src);
    s->src = NULL;
    P->current = s->node;
    uint64_t t0 = br_now_us();
    JSValue r = JS_EvalSourceBuffer(ctx, buf, s->len, s->name, JS_EVAL_TYPE_GLOBAL);
    JS_FreeSourceBuffer(P->rt, buf);
    int ok = !JS_IsException(r);
    if (!ok) { report_exception(s->name); P->st.scripts_failed++; }
    else P->st.scripts_run++;
    JS_FreeValue(ctx, r);
    run_jobs();
    P->current = NULL;
    unsigned ms = (unsigned)((br_now_us() - t0) / 1000u);
    if (ms > 300) {
        char t[16];
        snprintf(t, sizeof t, "%u ms", ms);
        say("js: %s took %s\n", s->name, t);
    }
    if (s->dynamic && !JS_IsUndefined(P->fn_script_done)) {
        JSValue a[2] = {wrap(s->node), JS_NewBool(ctx, ok)};
        JS_FreeValue(ctx, call(P->fn_script_done, 2, a, "script load event"));
        JS_FreeValue(ctx, a[0]);
    }
    s->state = S_DONE;
}

static int over(void) { return P->deadline && br_now_us() > P->deadline; }

void js_run(js_page_t *p, unsigned budget_ms, int32_t scroll)
{
    P = p;
    JSContext *ctx = p->ctx;
    JS_UpdateStackTop(p->rt);
    uint64_t t0 = br_now_us();
    p->deadline = t0 + (uint64_t)budget_ms * 1000u;
    if (scroll != p->scroll) { p->scroll = scroll; p->scrolled = 1; }

    /* answers */
    for (int i = 0; i < p->nreq; i++) {
        req_t *r = &p->reqs[i];
        if (r->state != 2) continue;
        r->state = 3;
        if (r->kind == JS_REQ_SCRIPT && r->script) {
            script_t *s = r->script;
            if (r->body && r->status >= 200 && r->status < 300) {
                s->src = r->body;
                s->len = r->len;
            } else {
                br_free(r->body);
                s->failed = 1;
            }
            r->body = NULL;
            s->state = S_READY;
        } else if (r->kind == JS_REQ_STYLE) {
            if (r->body && r->status == 200) {
                css_add_sheet(p->css, &p->doc->arena, r->body, r->len);
                p->dirty |= JS_DIRTY_SHEETS | JS_DIRTY_LAYOUT;
            }
            br_free(r->body);
            r->body = NULL;
        } else if (r->kind == JS_REQ_FETCH && !JS_IsUndefined(p->fn_deliver)) {
            JSValue a[3];
            a[0] = JS_NewInt32(ctx, r->id);
            a[1] = JS_NewInt32(ctx, r->status);
            a[2] = r->body ? JS_NewStringLen(ctx, r->body, r->len) : JS_NULL;
            br_free(r->body);
            r->body = NULL;
            JS_FreeValue(ctx, call(p->fn_deliver, 3, a, "fetch"));
            JS_FreeValue(ctx, a[2]);
        } else {
            br_free(r->body);
            r->body = NULL;
        }
        if (over()) break;
    }

    /* the parser's scripts, in order */
    while (p->scripts && !over()) {
        script_t *s = p->scripts;
        if (s->state == S_WAIT) break;
        if (s->state == S_READY) run_script(s);
        p->scripts = s->next;
        if (!p->scripts) p->stail = &p->scripts;
        free_script(s);
    }
    if (!p->scripts && !p->dcl_done && !over()) {
        p->dcl_done = 1;
        if (!JS_IsUndefined(p->fn_loaded)) JS_FreeValue(ctx, call(p->fn_loaded, 0, NULL, "DOMContentLoaded"));
    }
    /* scripts put in by scripts, as they become ready */
    for (script_t **sp = &p->dyn; *sp && !over();) {
        script_t *s = *sp;
        if (s->state == S_WAIT) { sp = &s->next; continue; }
        *sp = s->next;
        if (s->state == S_READY) run_script(s);
        free_script(s);
    }
    /* timers, frames, observers */
    if (!JS_IsUndefined(p->fn_tick) && !over()) {
        JSValue a[3] = {JS_NewFloat64(ctx, (double)br_now_us() / 1000.0),
                        JS_NewBool(ctx, p->laid_out), JS_NewBool(ctx, p->scrolled)};
        p->laid_out = p->scrolled = 0;
        JS_FreeValue(ctx, call(p->fn_tick, 3, a, "timers"));
    }
    p->deadline = 0;
    p->st.run_ms += (unsigned)((br_now_us() - t0) / 1000u);
}

int js_loading(js_page_t *p)
{
    if (p->scripts) return 1;
    for (int i = 0; i < p->nreq; i++) if (p->reqs[i].state < 3) return 1;
    for (script_t *s = p->dyn; s; s = s->next) if (s->state != S_DONE) return 1;
    return 0;
}

int64_t js_next_due(js_page_t *p)
{
    P = p;
    for (int i = 0; i < p->nreq; i++) if (p->reqs[i].state == 2) return 0;
    if (p->laid_out || p->scrolled) return 0;
    JSValue g = JS_GetGlobalObject(p->ctx);
    JSValue v = JS_GetPropertyStr(p->ctx, g, "__nextDue");
    double d = -1;
    if (JS_IsNumber(v)) JS_ToFloat64(p->ctx, &d, v);
    JS_FreeValue(p->ctx, v);
    JS_FreeValue(p->ctx, g);
    if (d < 0) return -1;
    double now = (double)br_now_us() / 1000.0;
    if (d <= now) return 0;
    return (int64_t)((d - now) * 1000.0);
}

int js_take_dirty(js_page_t *p)
{
    int d = p->dirty;
    p->dirty = 0;
    return d;
}

void js_laid_out(js_page_t *p, const page_t *pg)
{
    p->gen = pg->gen;
    p->page_h = pg->height;
    p->laid_out = 1;
}

int32_t js_scroll_to(js_page_t *p) { return p->scroll_req; }

int js_click(js_page_t *p, node_t *n)
{
    P = p;
    if (JS_IsUndefined(p->fn_click)) return 0;
    JS_UpdateStackTop(p->rt);
    p->deadline = br_now_us() + 3000000u;
    JSValue a = wrap(n);
    JSValue r = call(p->fn_click, 1, &a, "click");
    JS_FreeValue(p->ctx, a);
    int prevented = JS_ToBool(p->ctx, r) > 0;
    JS_FreeValue(p->ctx, r);
    p->deadline = 0;
    return prevented;
}

const char *js_navigate(js_page_t *p)
{
    static char out[URL_MAX];
    if (!p->nav) return NULL;
    snprintf(out, sizeof out, "%s", p->nav);
    br_free(p->nav);
    p->nav = NULL;
    return out;
}

void js_get_stats(js_page_t *p, js_stats_t *st)
{
    *st = p->st;
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(p->rt, &mu);
    st->heap_kb = (unsigned)(mu.malloc_size / 1024);
}
