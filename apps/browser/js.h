/*
 * ArgonOS browser - the page's scripts: QuickJS-ng with a DOM over our tree.
 *
 * Portable like the rest of the core: the platform file drives it.  Scripts
 * and everything the DOM does run on the engine's big stack; anything that
 * touches the network does not, so the engine never fetches by itself - it
 * leaves requests that the platform takes with js_request() and answers with
 * js_deliver(), and the next js_run() carries on with them.
 *
 *   js_open      after the page is parsed, styled and laid out once
 *   loop:        js_request -> fetch -> js_deliver ...
 *                js_run                  scripts in order, events, timers
 *                js_take_dirty -> cascade + layout again -> js_laid_out
 *   js_close     before the document goes
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_JS_H
#define BROWSER_JS_H

#include "css.h"
#include "layout.h"
#include "url.h"

typedef struct js_page js_page_t;

enum { JS_REQ_SCRIPT, JS_REQ_FETCH, JS_REQ_STYLE };

typedef struct {
    int id;
    int kind;
    char url[URL_MAX];
} js_req_t;

/* What changed for the platform (js_take_dirty). */
enum {
    JS_DIRTY_LAYOUT = 1,    /* the tree or an attribute: cascade + layout */
    JS_DIRTY_SHEETS = 2,    /* a <style> came: the sheets were added to css */
    JS_DIRTY_SCROLL = 4,    /* a script scrolled: js_scroll_to() */
};

typedef struct {
    int scripts_run, scripts_failed, scripts_blocked, scripts_skipped;
    unsigned run_ms;        /* engine time, all of it */
    unsigned heap_kb;       /* engine memory now */
} js_stats_t;

/* `vw`, `vh`: the viewport in device px; `url`: the page's address (base for
 * relative ones).  NULL when the engine could not start. */
js_page_t *js_open(doc_t *doc, css_ctx_t *css, const char *url, int vw, int vh);
/* The engine's memory limit for pages opened after this (0: the built-in). */
void js_set_mem_limit(size_t bytes);
void js_close(js_page_t *p);

/* The next thing to fetch; 0 when there is none. */
int js_request(js_page_t *p, js_req_t *out);
/* The answer to request `id`: body is br_malloc'd and now the engine's (NULL
 * on failure, status 0). */
void js_deliver(js_page_t *p, int id, int status, char *body, size_t len);

/* Run what is ready, for at most budget_ms (a script running longer is
 * stopped).  `scroll` is the page's scroll in device px. */
void js_run(js_page_t *p, unsigned budget_ms, int32_t scroll);

/* Still loading: scripts waiting for their text, or requests not answered. */
int js_loading(js_page_t *p);
/* Microseconds until the next timer (0: something is due now), -1 none. */
int64_t js_next_due(js_page_t *p);

int js_take_dirty(js_page_t *p);
/* After a layout: boxes are fresh (IntersectionObserver, rects). */
void js_laid_out(js_page_t *p, const page_t *pg);
/* A script set the scroll (window.scrollTo): where, device px. */
int32_t js_scroll_to(js_page_t *p);

/* The reader pressed Enter on n: a click.  Returns 1 when a script took it
 * (preventDefault) and the link should not be followed. */
int js_click(js_page_t *p, node_t *n);
/* A script asked to go elsewhere (location.href = ...): the address, once. */
const char *js_navigate(js_page_t *p);

void js_get_stats(js_page_t *p, js_stats_t *st);

#endif
