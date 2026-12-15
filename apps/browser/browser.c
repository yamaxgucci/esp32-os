/*
 * ArgonOS - BROWSER.AXE: a web browser for reading.
 *
 *   run browser.axe [url]
 *
 * Keys (from the console): arrows / j k scroll, space and PgDn/PgUp a page,
 * Tab / n p move between links, Enter opens one, b goes back, g asks for an
 * address, r reloads, q quits.
 *
 * The page is drawn into a 640x480 picture and that into the glass of the
 * Touch-LCD-2.8B (gfx->glass, ABI 0.69), turned when the panel is.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <argon/argon.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "br.h"
#include "css.h"
#include "html.h"
#include "js.h"
#include "layout.h"
#include "net.h"
#include "render.h"
#include "url.h"
#include "../jsbench/jsheap.h"

AG_APP_SIZED("BROWSER", "0.1", "argon", 0, 32 * 1024, 5200 * 1024);  /* the stack: a TLS handshake runs on it */

#define W 640
#define H 480
#define BAR 34
#define MAX_PAGE (1536 * 1024)
#define MAX_CSS (512 * 1024)
#define MAX_SHEETS 48
#define BIG_STACK (256 * 1024)  /* the engine's own limit is 192 KB of it (js.c) */
#define MAX_SCRIPT (768 * 1024)  /* a bigger bundle is an application, not a page */
#define MAX_FETCH (512 * 1024)
#define LOAD_BUDGET_MS 20000     /* scripts' share of opening a page */

/* ---- stylesheets kept between pages ---------------------------------------
 * Every page of a site links the same sheets (Wikipedia: three, ~220 KB), and
 * fetching them again cost ~0.9 s a page over https even on a kept
 * connection.  The text is kept by URL, the least recently used going first
 * past CSS_CACHE bytes. */
#define CSS_CACHE (1024 * 1024)
#define CSS_SLOTS 16

typedef struct {
    char url[URL_MAX];
    char *body;
    size_t len;
    unsigned used;
} css_entry_t;

static css_entry_t s_css[CSS_SLOTS];
static size_t s_css_bytes;
static unsigned s_css_clock;

static css_entry_t *css_cache_find(const char *url)
{
    for (int i = 0; i < CSS_SLOTS; i++)
        if (s_css[i].body && strcmp(s_css[i].url, url) == 0) {
            s_css[i].used = ++s_css_clock;
            return &s_css[i];
        }
    return NULL;
}

static void css_cache_drop(css_entry_t *e)
{
    s_css_bytes -= e->len;
    br_free(e->body);
    e->body = NULL;
    e->len = 0;
}

/* 1 when the cache took ownership of body. */
static int css_cache_put(const char *url, char *body, size_t len)
{
    if (len > CSS_CACHE / 2 || strlen(url) >= URL_MAX) return 0;
    for (;;) {
        css_entry_t *free_slot = NULL, *oldest = NULL;
        for (int i = 0; i < CSS_SLOTS; i++) {
            if (!s_css[i].body) { if (!free_slot) free_slot = &s_css[i]; }
            else if (!oldest || s_css[i].used < oldest->used) oldest = &s_css[i];
        }
        if (free_slot && s_css_bytes + len <= CSS_CACHE) {
            snprintf(free_slot->url, URL_MAX, "%s", url);
            free_slot->body = body;
            free_slot->len = len;
            free_slot->used = ++s_css_clock;
            s_css_bytes += len;
            return 1;
        }
        if (!oldest) return 0;
        css_cache_drop(oldest);
    }
}

static void css_cache_clear(void)
{
    for (int i = 0; i < CSS_SLOTS; i++)
        if (s_css[i].body) css_cache_drop(&s_css[i]);
}

/* ---- platform ------------------------------------------------------------ */

void *br_malloc(size_t n) { return jsheap_malloc(n); }
void *br_realloc(void *p, size_t n) { return jsheap_realloc(p, n); }
void br_free(void *p) { jsheap_free(p); }
size_t br_usable(const void *p) { return jsheap_usable(p); }
uint64_t br_now_us(void) { return (uint64_t)ag_micros(); }

static char s_log[2048];
static size_t s_loglen;
static int s_on_big_stack;

void br_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (s_on_big_stack) {
        /* nothing on the big stack may reach the console: keep it for later */
        int n = vsnprintf(s_log + s_loglen, sizeof s_log - s_loglen, fmt, ap);
        if (n > 0) s_loglen += (size_t)n;
        if (s_loglen >= sizeof s_log) s_loglen = sizeof s_log - 1;
    } else {
        char line[256];
        vsnprintf(line, sizeof line, fmt, ap);
        ag_print(line);
    }
    va_end(ap);
}

static void log_flush(void)
{
    if (s_loglen) {
        s_log[s_loglen] = 0;
        ag_print(s_log);
        s_loglen = 0;
    }
}

extern void argon_call_on_stack(void *top, void (*fn)(void *), void *arg);
static char *s_stack;

static void run_big(void (*fn)(void *), void *arg)
{
    s_on_big_stack = 1;
    argon_call_on_stack(s_stack + BIG_STACK, fn, arg);
    s_on_big_stack = 0;
    log_flush();
}

/* ---- state --------------------------------------------------------------- */

static struct {
    ag_glass_t gl;
    int have_glass;
    uint16_t *pic;           /* W x H picture */
    fb_t fb;
    doc_t doc;
    int have_doc;
    css_ctx_t css;
    page_t pg;
    char url[URL_MAX];
    char status[160];
    int32_t scroll;
    int focus;               /* index into pg.links, -1 none */
    char *html;              /* the page source; text nodes point into the doc */
    char history[16][URL_MAX];
    int hist_n;
    js_page_t *js;           /* the page's scripts, while it has some */
    int scripts;             /* run scripts at all ('J' toggles) */
} B;

/* ---- the glass ----------------------------------------------------------- */

static void show(void)
{
    if (!B.have_glass) return;
    int32_t bi = g_ag_api->gfx->glass_back();
    uint16_t *g = (uint16_t *)B.gl.buf[bi];
    const int gw = B.gl.glass_w;
    if (B.gl.turn) {
        /* picture (x, y) -> glass row x, column gw-1-y */
        for (int x = 0; x < W; x++) {
            uint16_t *row = g + (size_t)x * gw;
            const uint16_t *src = B.pic + x;
            for (int y = 0; y < H; y++) row[gw - 1 - y] = src[(size_t)y * W];
        }
    } else {
        for (int y = 0; y < H; y++) memcpy(g + (size_t)y * gw, B.pic + (size_t)y * W, W * 2);
    }
    g_ag_api->gfx->glass_show();
}

static void draw_bar(void)
{
    fb_t bar = {B.pic, W, BAR, W};
    render_fill(&bar, 0, 0, W, BAR, 0x2B3A4A);
    const font_face_t *f = font_pick(18, 0);
    const char *t = B.status[0] ? B.status
                  : (B.have_doc && B.doc.title && *B.doc.title) ? B.doc.title : B.url;
    render_text(&bar, 8, BAR / 2 + f->ascent / 2 - 1, f, t, (int)strlen(t), 0xFFFFFF, W - 70);
    if (B.have_doc && B.pg.height > H - BAR) {
        char pct[16];
        int p = (int)((int64_t)(B.scroll + H - BAR) * 100 / B.pg.height);
        if (p > 100) p = 100;
        snprintf(pct, sizeof pct, "%d%%", p);
        render_text(&bar, W - 52, BAR / 2 + f->ascent / 2 - 1, f, pct, (int)strlen(pct), 0xA8C0D8, W);
    }
}

static void draw_page(void *arg)
{
    (void)arg;
    fb_t content = {B.pic + (size_t)BAR * W, W, H - BAR, W};
    if (B.have_doc) {
        const node_t *focus = (B.focus >= 0 && B.focus < B.pg.nlinks) ? B.pg.links[B.focus] : NULL;
        render_page(&content, &B.pg, B.scroll, focus);
    } else {
        render_fill(&content, 0, 0, W, H - BAR, 0xFFFFFF);
    }
    draw_bar();
}

static void redraw(void)
{
    uint64_t t0 = br_now_us();
    run_big(draw_page, NULL);
    uint64_t t1 = br_now_us();
    show();
    (void)t0;
    (void)t1;
}

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(B.status, sizeof B.status, fmt, ap);
    va_end(ap);
    ag_printf("browser: %s\n", B.status);
    redraw();
}

/* ---- loading ------------------------------------------------------------- */

typedef struct {
    const char *css[MAX_SHEETS];
    size_t css_len[MAX_SHEETS];
    int ncss;
    int ok;
    unsigned parse_ms, css_ms, cascade_ms, layout_ms;
} build_t;

static void js_close_job(void *arg) { (void)arg; js_close(B.js); }

static void free_page(void)
{
    if (B.js) {
        run_big(js_close_job, NULL);
        B.js = NULL;
    }
    if (B.have_doc) {
        layout_free(&B.pg);
        css_free(&B.css);
        html_free(&B.doc);
        B.have_doc = 0;
    }
    br_free(B.html);
    B.html = NULL;
}

static void parse_job(void *arg)
{
    build_t *bj = (build_t *)arg;
    uint64_t t0 = br_now_us();
    bj->ok = html_parse(&B.doc, B.html, strlen(B.html), NULL) == 0;
    bj->parse_ms = (unsigned)((br_now_us() - t0) / 1000u);
}

static void collect_styles(node_t *n, build_t *bj, int inline_only)
{
    for (node_t *c = n->first; c; c = c->next) {
        if (c->type != N_ELEM) continue;
        if (inline_only && c->tag == T_style && c->first && c->first->type == N_TEXT) {
            const char *media = node_attr(c, "media");
            if (!media || strstr(media, "screen") || strstr(media, "all")) {
                css_add_sheet(&B.css, &B.doc.arena, c->first->text, (size_t)c->first->text_len);
            }
        }
        collect_styles(c, bj, inline_only);
    }
}

static void style_job(void *arg)
{
    build_t *bj = (build_t *)arg;
    uint64_t t0 = br_now_us();
    css_init(&B.css, W, H - BAR);
    B.css.scripting = B.scripts;
    for (int i = 0; i < bj->ncss; i++) {
        css_add_sheet(&B.css, &B.doc.arena, bj->css[i], bj->css_len[i]);
    }
    collect_styles(B.doc.root, bj, 1);
    uint64_t t1 = br_now_us();
    css_compute(&B.css, &B.doc);
    uint64_t t2 = br_now_us();
    layout_page(&B.pg, &B.doc, W);
    uint64_t t3 = br_now_us();
    bj->css_ms = (unsigned)((t1 - t0) / 1000u);
    bj->cascade_ms = (unsigned)((t2 - t1) / 1000u);
    bj->layout_ms = (unsigned)((t3 - t2) / 1000u);
}

static char *read_local(const char *path, size_t *len)
{
    ag_handle_t h = ag_open(path, AG_O_RDONLY);
    if ((int32_t)h < 0) return NULL;
    size_t cap = 64 * 1024, n = 0;
    char *b = (char *)br_malloc(cap + 1);
    while (b) {
        if (n == cap) {
            char *nb = (char *)br_realloc(b, cap * 2 + 1);
            if (!nb) break;
            b = nb;
            cap *= 2;
        }
        int32_t r = ag_read(h, b + n, cap - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    ag_close(h);
    if (b) b[n] = 0;
    *len = n;
    return b;
}

/* ---- the page's scripts ---------------------------------------------------
 * The engine and everything it does run on the big stack; what it fetches is
 * fetched here, on the program's own, between its runs (js.h). */

static void clamp_scroll(void);
static char s_nav[URL_MAX];     /* a script sent the page elsewhere */
static unsigned s_relayout_ms, s_relayouts;
static int64_t s_due;

static void js_open_job(void *arg)
{
    (void)arg;
    B.js = js_open(&B.doc, &B.css, B.url, W, H - BAR);
    if (B.js) js_laid_out(B.js, &B.pg);
}

static void js_run_job(void *arg) { js_run(B.js, *(unsigned *)arg, B.scroll); }
static void js_due_job(void *arg) { (void)arg; s_due = js_next_due(B.js); }

static void relayout_job(void *arg)
{
    (void)arg;
    uint64_t t0 = br_now_us();
    css_compute(&B.css, &B.doc);
    layout_free(&B.pg);
    layout_page(&B.pg, &B.doc, W);
    js_laid_out(B.js, &B.pg);
    s_relayout_ms += (unsigned)((br_now_us() - t0) / 1000u);
    s_relayouts++;
}

static void js_fetch_one(const js_req_t *rq)
{
    size_t max = rq->kind == JS_REQ_SCRIPT ? MAX_SCRIPT : MAX_FETCH;
    if (rq->kind == JS_REQ_STYLE) {
        css_entry_t *ce = css_cache_find(rq->url);
        if (ce) {
            char *copy = (char *)br_malloc(ce->len + 1);
            if (copy) memcpy(copy, ce->body, ce->len + 1);
            js_deliver(B.js, rq->id, copy ? 200 : 0, copy, ce->len);
            return;
        }
        max = MAX_CSS;
    }
    http_resp_t r;
    if (http_get(rq->url, &r, max) != 0) {
        ag_printf("browser: script fetch %s: %s\n", rq->url, r.err);
        js_deliver(B.js, rq->id, 0, NULL, 0);
        return;
    }
    if (r.len >= max) {
        ag_printf("browser: %s is over %u KB - not run\n", rq->url, (unsigned)(max / 1024));
        http_free(&r);
        js_deliver(B.js, rq->id, 0, NULL, 0);
        return;
    }
    js_deliver(B.js, rq->id, r.status, r.body, r.len);
}

/* One round: fetch what the scripts asked for, run them, lay out again if
 * they changed the page.  Returns 1 when the picture needs drawing. */
static int js_pump(unsigned budget_ms, int opening)
{
    js_req_t rq;
    int changed = 0, n = 0;
    while (js_request(B.js, &rq)) {
        if (opening) {
            const char *slash = strrchr(rq.url, '/');
            say("script %d: %.60s", ++n, slash && slash[1] ? slash + 1 : rq.url);
        }
        js_fetch_one(&rq);
    }
    run_big(js_run_job, &budget_ms);
    int d = js_take_dirty(B.js);
    if (d & JS_DIRTY_SCROLL) {
        B.scroll = js_scroll_to(B.js);
        changed = 1;
    }
    if (d & (JS_DIRTY_LAYOUT | JS_DIRTY_SHEETS)) {
        run_big(relayout_job, NULL);
        if (B.focus >= B.pg.nlinks) B.focus = -1;
        changed = 1;
    }
    const char *nav = js_navigate(B.js);
    if (nav && !s_nav[0]) snprintf(s_nav, sizeof s_nav, "%s", nav);
    return changed;
}

static void stats_job(void *arg)
{
    js_stats_t *st = (js_stats_t *)arg;
    js_get_stats(B.js, st);
}

static void scripts_start(void)
{
    uint64_t t0 = br_now_us();
    s_relayout_ms = s_relayouts = 0;
    /* what the page left, less room for laying it out again and the fetches */
    jsheap_stats_t h0;
    jsheap_stats(&h0);
    size_t lim = h0.largest > (1536u << 10) ? h0.largest - (1024u << 10) : (512u << 10);
    js_set_mem_limit(lim);
    run_big(js_open_job, NULL);
    if (!B.js) {
        ag_print("browser: the script engine did not start\n");
        return;
    }
    while (br_now_us() - t0 < (uint64_t)LOAD_BUDGET_MS * 1000u && !s_nav[0]) {
        if (js_pump(3000, 1)) {
            clamp_scroll();
            redraw();
        }
        if (js_loading(B.js)) continue;
        run_big(js_due_job, NULL);
        if (s_due < 0 || s_due > 1500000) break;   /* only slow timers left */
        if (ag_kbhit()) break;                     /* the reader wants to act */
        if (s_due > 0) ag_delay((uint32_t)(s_due / 1000 > 50 ? 50 : s_due / 1000 + 1));
    }
    js_stats_t st;
    run_big(stats_job, &st);
    jsheap_stats_t hs;
    jsheap_stats(&hs);
    ag_printf("browser: scripts %d run, %d failed, %d blocked, %d modules skipped; engine %u ms, "
              "%u KB; %u relayouts %u ms; %u ms in all; heap %u KB used, %u KB largest free\n",
              st.scripts_run, st.scripts_failed, st.scripts_blocked, st.scripts_skipped,
              st.run_ms, st.heap_kb, s_relayouts, s_relayout_ms,
              (unsigned)((br_now_us() - t0) / 1000u), (unsigned)(hs.used / 1024),
              (unsigned)(hs.largest / 1024));
    B.status[0] = 0;
    redraw();
}

static void load(const char *target, int push_history)
{
    char url[URL_MAX];
    snprintf(url, sizeof url, "%s", target);
    if (push_history && B.url[0] && B.hist_n < 16) {
        snprintf(B.history[B.hist_n++], URL_MAX, "%s", B.url);
    }
    free_page();
    snprintf(B.url, sizeof B.url, "%s", url);
    B.scroll = 0;
    B.focus = -1;
    say("%s ...", url);

    uint64_t t0 = br_now_us();
    size_t len = 0;
    char charset[24] = "";
    int local = (url[1] == ':' && url[2] == '\\');
    if (local) {
        B.html = read_local(url, &len);
        if (!B.html) { say("cannot read %s", url); return; }
    } else {
        http_resp_t r;
        if (http_get(url, &r, MAX_PAGE) != 0) {
            say("%s", r.err);
            return;
        }
        snprintf(B.url, sizeof B.url, "%s", r.url);
        snprintf(charset, sizeof charset, "%s", r.charset);
        B.html = r.body;
        len = r.len;
        ag_printf("browser: %s %d, %u KB in %u ms\n", r.url, r.status,
                  (unsigned)(len / 1024), r.ms);
    }
    unsigned fetch_ms = (unsigned)((br_now_us() - t0) / 1000u);
    build_t bj;
    memset(&bj, 0, sizeof bj);
    run_big(parse_job, &bj);
    /* the tree holds copies of everything it needs from the source */
    br_free(B.html);
    B.html = NULL;
    if (!bj.ok) { say("out of memory reading the page"); free_page(); return; }
    B.have_doc = 1;

    /* linked stylesheets, fetched here (the network is not for the big stack) */
    size_t css_total = 0;
    char *css_bufs[MAX_SHEETS];
    int nb = 0, css_cached = 0;
    unsigned css_fetch_ms = 0;
    if (!local) {
        node_t *stack[64];
        int sp = 0;
        stack[sp++] = B.doc.root;
        while (sp && bj.ncss < MAX_SHEETS) {
            node_t *n = stack[--sp];
            for (node_t *c = n->last; c; c = c->prev) {
                if (c->type != N_ELEM) continue;
                if (c->tag == T_link) {
                    const char *rel = node_attr(c, "rel"), *href = node_attr(c, "href");
                    const char *media = node_attr(c, "media");
                    if (rel && href && strstr(rel, "stylesheet") && !strstr(rel, "alternate") &&
                        (!media || strstr(media, "screen") || strstr(media, "all")) &&
                        css_total < MAX_CSS && bj.ncss < MAX_SHEETS) {
                        char cu[URL_MAX];
                        if (url_resolve(cu, B.url, href) == 0) {
                            css_entry_t *ce = css_cache_find(cu);
                            if (ce) {
                                bj.css[bj.ncss] = ce->body;
                                bj.css_len[bj.ncss] = ce->len;
                                bj.ncss++;
                                css_total += ce->len;
                                css_cached++;
                                continue;
                            }
                            say("style %d ...", bj.ncss + 1);
                            http_resp_t r;
                            uint64_t ct = br_now_us();
                            if (http_get(cu, &r, MAX_CSS - css_total) == 0 && r.status == 200) {
                                if (!css_cache_put(cu, r.body, r.len)) css_bufs[nb++] = r.body;
                                bj.css[bj.ncss] = r.body;
                                bj.css_len[bj.ncss] = r.len;
                                bj.ncss++;
                                css_total += r.len;
                            } else {
                                http_free(&r);
                            }
                            css_fetch_ms += (unsigned)((br_now_us() - ct) / 1000u);
                        }
                    }
                } else if (sp < 64 && c->first && c->tag != T_script && c->tag != T_style) {
                    stack[sp++] = c;
                }
            }
        }
    }
    run_big(style_job, &bj);
    /* the sheets were parsed into the page arena; the raw text can go */
    for (int i = 0; i < nb; i++) br_free(css_bufs[i]);
    B.status[0] = 0;
    jsheap_stats_t hs;
    jsheap_stats(&hs);
    ag_printf("browser: fetch %u ms, parse %u ms, %d sheets (%u KB, %d kept) fetched in %u ms, "
              "css %u ms (%d rules), cascade %u ms, layout %u ms: %d elements, %d frags, "
              "%d links, %d px; heap %u KB used, %u KB largest free\n",
              fetch_ms, bj.parse_ms, bj.ncss, (unsigned)(css_total / 1024), css_cached, css_fetch_ms,
              bj.css_ms, B.css.rules, bj.cascade_ms, bj.layout_ms, B.doc.elements, B.pg.frags,
              B.pg.nlinks, (int)B.pg.height, (unsigned)(hs.used / 1024),
              (unsigned)(hs.largest / 1024));
    redraw();
    if (B.scripts) scripts_start();
}

/* ---- a picture of the screen, for whoever is debugging ------------------- */

/* 'S': send the 640x480 RGB565 picture to host:8091 (a raw TCP receiver),
 * so the glass can be looked at from the PC. */
static void screenshot(void)
{
    const char *host = "192.168.0.172";
    uint32_t addr = 0;
    if (!g_ag_api->net || g_ag_api->net->resolve(host, &addr) != AG_OK) return;
    ag_handle_t h = ag_tcp_connect(addr, 8091, 5000);
    if ((int32_t)h < 0) { ag_print("browser: no screenshot receiver\n"); return; }
    const uint8_t *p = (const uint8_t *)B.pic;
    size_t left = (size_t)W * H * 2;
    while (left) {
        int32_t w = ag_net_send(h, p, left > 4096 ? 4096 : left);
        if (w <= 0) break;
        p += w;
        left -= (size_t)w;
    }
    ag_net_close(h);
    ag_printf("browser: screenshot sent, %u bytes left\n", (unsigned)left);
}

/* ---- input --------------------------------------------------------------- */

enum { K_UP = 1000, K_DOWN, K_LEFT, K_RIGHT, K_PGUP, K_PGDN, K_HOME, K_END };

static int read_key(void)
{
    int c = ag_getch();
    if (c != 27) return c;
    /* an escape sequence, if more is coming at once */
    uint64_t t = br_now_us();
    while (!ag_kbhit()) {
        if (br_now_us() - t > 50000) return 27;
        ag_delay(2);
    }
    int c1 = ag_getch();
    if (c1 != '[' && c1 != 'O') return c1;
    int c2 = ag_getch();
    switch (c2) {
    case 'A': return K_UP;
    case 'B': return K_DOWN;
    case 'C': return K_RIGHT;
    case 'D': return K_LEFT;
    case 'H': return K_HOME;
    case 'F': return K_END;
    case '5': ag_getch(); return K_PGUP;
    case '6': ag_getch(); return K_PGDN;
    case '1': ag_getch(); return K_HOME;
    case '4': ag_getch(); return K_END;
    }
    return 0;
}

static int32_t link_y(int i)
{
    node_t *l = B.pg.links[i];
    for (frag_t *f = B.pg.first; f; f = f->next) {
        if (f->link == l) return f->kind == FR_TEXT ? f->y - f->face->ascent : f->y;
    }
    return -1;
}

static void clamp_scroll(void)
{
    int32_t max = B.pg.height - (H - BAR);
    if (B.scroll > max) B.scroll = max;
    if (B.scroll < 0) B.scroll = 0;
}

static void move_focus(int dir)
{
    if (!B.have_doc || B.pg.nlinks == 0) return;
    int view = H - BAR;
    int i = B.focus;
    int32_t fy = (i >= 0 && i < B.pg.nlinks) ? link_y(i) : -1;
    if (fy < B.scroll || fy > B.scroll + view - 30) {
        /* nothing focused on this screen: start from the screen, not the top */
        i = -1;
        for (int k = 0; k < B.pg.nlinks; k++) {
            int32_t y = link_y(k);
            if (y >= B.scroll) {
                if (dir > 0) { i = k - 1; break; }
                i = k;
                break;
            }
        }
        if (i < -1) i = -1;
    }
    for (int k = 0; k < B.pg.nlinks; k++) {
        i = i < 0 ? (dir > 0 ? 0 : B.pg.nlinks - 1) : i + dir;
        if (i < 0 || i >= B.pg.nlinks) return;
        int32_t y = link_y(i);
        if (y < 0) continue;
        /* prefer links on screen; scroll to the next one otherwise */
        if (y < B.scroll || y > B.scroll + view - 30) {
            B.scroll = y - view / 3;
            clamp_scroll();
        }
        B.focus = i;
        return;
    }
}

static void ask_url(void)
{
    say("type an address in the console");
    ag_print("\nbrowser: address> ");
    char line[URL_MAX];
    int n = ag_readline(line, sizeof line);
    if (n <= 0) { B.status[0] = 0; redraw(); return; }
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    if (!line[0]) { B.status[0] = 0; redraw(); return; }
    char url[URL_MAX];
    if (!strstr(line, "://") && !(line[1] == ':' && line[2] == '\\')) snprintf(url, sizeof url, "http://%s", line);
    else snprintf(url, sizeof url, "%s", line);
    load(url, 1);
}

static node_t *s_click;
static int s_prevented;
static void click_job(void *arg) { (void)arg; s_prevented = js_click(B.js, s_click); }

/* A key, running the page's timers while none comes. */
static int wait_key(void)
{
    for (;;) {
        if (ag_kbhit()) return read_key();
        if (B.js && !s_nav[0]) {
            run_big(js_due_job, NULL);
            if (s_due == 0) {
                if (js_pump(500, 0)) {
                    clamp_scroll();
                    redraw();
                }
                continue;
            }
        }
        if (s_nav[0]) return -1;
        ag_delay(20);
    }
}

int ag_main(int argc, char **argv)
{
    /* the heap: the largest block the arena gives, less a margin */
    s_stack = (char *)malloc(BIG_STACK);
    size_t region = 5200u * 1024u;
    void *mem = NULL;
    while (region > (512u << 10) && (mem = malloc(region)) == NULL) region -= 32u << 10;
    if (mem) { free(mem); region -= 96u << 10; mem = malloc(region); }
    if (!s_stack || !mem || jsheap_init(mem, region)) {
        ag_print("browser: not enough memory\n");
        return 1;
    }
#ifdef FONT_PACKED
    if (font_unpack() != 0) {
        ag_print("browser: no memory for the fonts\n");
        return 1;
    }
#endif
    B.pic = (uint16_t *)jsheap_malloc((size_t)W * H * 2);
    if (!B.pic) { ag_print("browser: no memory for the picture\n"); return 1; }
    B.fb = (fb_t){B.pic, W, H, W};

    ag_gfxinfo_t info;
    if (ag_gfx_acquire(&info) == AG_OK && AG_HAS(g_ag_api->gfx, glass) &&
        g_ag_api->gfx->glass(&B.gl) == AG_OK) {
        B.have_glass = 1;
    } else {
        ag_print("browser: no glass on this display; drawing nowhere\n");
    }
    ag_printf("browser: heap %u KB, glass %ux%u%s, TLS %s\n", (unsigned)(region / 1024),
              (unsigned)B.gl.glass_w, (unsigned)B.gl.glass_h, B.gl.turn ? " turned" : "",
              net_has_tls() ? "yes" : "no");
    if (g_ag_api->net && g_ag_api->net->wait_ready) g_ag_api->net->wait_ready(8000);

    B.focus = -1;
    B.scripts = !(argc > 2 && strcmp(argv[2], "nojs") == 0);
    load(argc > 1 ? argv[1] : "http://info.cern.ch/", 0);

    for (;;) {
        int k = wait_key();
        if (s_nav[0]) {
            char next[URL_MAX];
            snprintf(next, sizeof next, "%s", s_nav);
            s_nav[0] = 0;
            load(next, 1);
            continue;
        }
        int view = H - BAR;
        int moved = 1;
        switch (k) {
        case 'q': case 'Q':
            net_close_idle();
            css_cache_clear();
            free_page();
            if (B.have_glass) ag_gfx_release();
            return 0;
        case K_DOWN: case 'j': B.scroll += view / 8; break;
        case K_UP: case 'k': B.scroll -= view / 8; break;
        case ' ': case K_PGDN: case 'f': B.scroll += view - 40; break;
        case K_PGUP: case 'u': B.scroll -= view - 40; break;
        case K_HOME: B.scroll = 0; break;
        case K_END: case 'G': B.scroll = B.pg.height; break;
        case '\t': case 'n': move_focus(1); break;
        case 'p': move_focus(-1); break;
        case '\r': case '\n':
            if (B.focus >= 0 && B.focus < B.pg.nlinks && B.js) {
                /* the page's own handlers first: a script may take the click */
                s_click = B.pg.links[B.focus];
                run_big(click_job, NULL);
                js_pump(1000, 0);
                if (s_prevented || s_nav[0] || B.focus >= B.pg.nlinks) {
                    clamp_scroll();
                    redraw();
                    moved = 0;
                    break;
                }
            }
            if (B.focus >= 0 && B.focus < B.pg.nlinks) {
                const char *href = node_attr(B.pg.links[B.focus], "href");
                char next[URL_MAX];
                const char *base = B.doc.base ? B.doc.base : B.url;
                char basebuf[URL_MAX];
                if (B.doc.base && url_resolve(basebuf, B.url, B.doc.base) == 0) base = basebuf;
                if (href && url_resolve(next, base, href) == 0) {
                    load(next, 1);
                    moved = 0;
                }
            }
            break;
        case 'b': case 8: case 127:
            if (B.hist_n > 0) {
                char prev[URL_MAX];
                snprintf(prev, sizeof prev, "%s", B.history[--B.hist_n]);
                load(prev, 0);
                moved = 0;
            }
            break;
        case 'r': {
            char cur[URL_MAX];
            snprintf(cur, sizeof cur, "%s", B.url);
            load(cur, 0);
            moved = 0;
            break;
        }
        case 'g': ask_url(); moved = 0; break;
        case 'S': screenshot(); moved = 0; break;
        case 'J': {
            /* scripts off / on, and the page again */
            char cur[URL_MAX];
            B.scripts = !B.scripts;
            ag_printf("browser: scripts %s\n", B.scripts ? "on" : "off");
            snprintf(cur, sizeof cur, "%s", B.url);
            load(cur, 0);
            moved = 0;
            break;
        }
        default: moved = 0; break;
        }
        if (moved) {
            clamp_scroll();
            redraw();
            /* scroll events, and what comes into view (lazy loading) */
            if (B.js && js_pump(500, 0)) {
                clamp_scroll();
                redraw();
            }
        }
    }
}
