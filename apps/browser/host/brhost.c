/*
 * ArgonOS browser on the PC: a page and its stylesheets into a picture, so
 * that layout can be worked on against real sites without the board.
 *
 *   brhost page.html [style.css ...] -o page.ppm [-w 640] [-h 4000]
 *          [-js URL] [-jt seconds] [-scroll] [-t text.txt]
 *
 * -js runs the page's scripts as the board does, URL being the page's own
 * address; what they fetch comes through curl.  -scroll then scrolls to the
 * bottom a screen at a time (lazy loading), -t writes the page's text.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "../br.h"
#include "../css.h"
#include "../html.h"
#include "../js.h"
#include "../layout.h"
#include "../render.h"

#include <malloc.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void *br_malloc(size_t n) { return malloc(n); }
void *br_realloc(void *p, size_t n) { return realloc(p, n); }
void br_free(void *p) { free(p); }
size_t br_usable(const void *p) { return p ? _msize((void *)p) : 0; }
uint64_t br_now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}
void br_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    fclose(f);
    b[n] = 0;
    *len = (size_t)n;
    return b;
}

static int fetch_url(const char *url, char **body, size_t *len)
{
    char tmp[64], cmd[2600];
    snprintf(tmp, sizeof tmp, "brhost-fetch-%d.tmp", (int)(br_now_us() % 100000));
    if (strchr(url, '"')) return 0;
    snprintf(cmd, sizeof cmd,
             "curl.exe -s -L --compressed --max-time 20 -A \"Mozilla/5.0 (Linux; Android 10; ArgonOS) "
             "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Mobile Safari/537.36\" "
             "-o %s -w \"%%{http_code}\" \"%s\"", tmp, url);
    FILE *p = popen(cmd, "r");
    if (!p) return 0;
    int status = 0;
    if (fscanf(p, "%d", &status) != 1) status = 0;
    pclose(p);
    *body = slurp(tmp, len);
    remove(tmp);
    if (!*body) return 0;
    if (status == 0 && strncmp(url, "file:", 5) == 0) status = 200;   /* curl says 000 for files */
    return status;
}

static void dump_text(const page_t *pg, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int32_t y = -1;
    for (const frag_t *fr = pg->first; fr; fr = fr->next) {
        if (fr->kind != FR_TEXT && fr->kind != FR_IMG) continue;
        if (y >= 0 && fr->y > y + 4) fputc('\n', f);
        else if (y >= 0) fputc(' ', f);
        y = fr->y;
        if (fr->kind == FR_IMG) fputs("[img]", f);
        else fwrite(fr->text, 1, (size_t)fr->len, f);
    }
    fputc('\n', f);
    fclose(f);
}

static void relayout(css_ctx_t *css, doc_t *doc, page_t *pg, int width)
{
    css_compute(css, doc);
    layout_free(pg);
    layout_page(pg, doc, width);
}

/* the board's loop: requests -> fetch -> deliver, run, lay out again */
static void js_drive(js_page_t *jp, css_ctx_t *css, doc_t *doc, page_t *pg, int width,
                     int32_t scroll, unsigned seconds, int *relayouts)
{
    uint64_t end = br_now_us() + (uint64_t)seconds * 1000000u;
    while (br_now_us() < end) {
        js_req_t rq;
        while (js_request(jp, &rq)) {
            char *body = NULL;
            size_t len = 0;
            uint64_t t = br_now_us();
            int st = fetch_url(rq.url, &body, &len);
            fprintf(stderr, "  fetch %s %d, %u KB, %u ms\n", rq.url, st, (unsigned)(len / 1024),
                    (unsigned)((br_now_us() - t) / 1000));
            js_deliver(jp, rq.id, st, body, len);
        }
        js_run(jp, 3000, scroll);
        int d = js_take_dirty(jp);
        if (d & (JS_DIRTY_LAYOUT | JS_DIRTY_SHEETS)) {
            relayout(css, doc, pg, width);
            js_laid_out(jp, pg);
            (*relayouts)++;
            continue;
        }
        if (js_loading(jp)) continue;
        int64_t due = js_next_due(jp);
        if (due < 0 || due > 1500000) break;
        if (due > 0) {
            struct timespec ts = {0, (long)(due > 200000 ? 200000 : due) * 1000};
            nanosleep(&ts, NULL);
        }
    }
}

static void add_style_blocks(css_ctx_t *css, doc_t *doc, node_t *n)
{
    for (node_t *c = n->first; c; c = c->next) {
        if (c->type != N_ELEM) continue;
        if (c->tag == T_style && c->first && c->first->type == N_TEXT) {
            const char *media = node_attr(c, "media");
            if (!media || strstr(media, "screen") || strstr(media, "all")) {
                css_add_sheet(css, &doc->arena, c->first->text, (size_t)c->first->text_len);
            }
        }
        add_style_blocks(css, doc, c);
    }
}

int main(int argc, char **argv)
{
    const char *in = NULL, *out = "page.ppm";
    const char *sheets[32];
    int ns = 0, width = 640, maxh = 6000;
    const char *js_url = NULL, *text_out = NULL;
    int js_seconds = 30, do_scroll = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "-js") && i + 1 < argc) js_url = argv[++i];
        else if (!strcmp(argv[i], "-jt") && i + 1 < argc) js_seconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-scroll")) do_scroll = 1;
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) text_out = argv[++i];
        else if (!strcmp(argv[i], "-w") && i + 1 < argc) width = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-h") && i + 1 < argc) maxh = atoi(argv[++i]);
        else if (!in) in = argv[i];
        else if (ns < 32) sheets[ns++] = argv[i];
    }
    if (!in) {
        fprintf(stderr, "usage: brhost page.html [style.css ...] -o out.ppm\n");
        return 2;
    }
    size_t len;
    char *src = slurp(in, &len);
    if (!src) { fprintf(stderr, "cannot read %s\n", in); return 1; }

    uint64_t t0 = br_now_us();
    doc_t doc;
    if (html_parse(&doc, src, len, NULL)) { fprintf(stderr, "parse: out of memory\n"); return 1; }
    uint64_t t1 = br_now_us();
    css_ctx_t css;
    css_init(&css, width, 480);
    css.scripting = js_url != NULL;
    for (int i = 0; i < ns; i++) {
        size_t sl;
        char *s = slurp(sheets[i], &sl);
        if (s) {
            char *keep = arena_strndup(&doc.arena, s, sl);
            css_add_sheet(&css, &doc.arena, keep, sl);
            free(s);
        }
    }
    add_style_blocks(&css, &doc, doc.root);
    uint64_t t2 = br_now_us();
    css_compute(&css, &doc);
    uint64_t t3 = br_now_us();
    page_t pg;
    layout_page(&pg, &doc, width);
    uint64_t t4 = br_now_us();
    fprintf(stderr, "before scripts: %d frags, page %d px\n", pg.frags, (int)pg.height);

    if (js_url) {
        uint64_t j0 = br_now_us();
        js_page_t *jp = js_open(&doc, &css, js_url, width, 446);
        if (!jp) {
            fprintf(stderr, "js: the engine did not start\n");
        } else {
            js_laid_out(jp, &pg);
            int relayouts = 0;
            js_drive(jp, &css, &doc, &pg, width, 0, (unsigned)js_seconds, &relayouts);
            if (do_scroll) {
                for (int32_t y = 0; y < pg.height && br_now_us() - j0 < 120000000u; y += 446) {
                    js_drive(jp, &css, &doc, &pg, width, y, 10, &relayouts);
                }
            }
            js_stats_t st;
            js_get_stats(jp, &st);
            fprintf(stderr, "js: %d scripts run, %d failed, %d blocked, %d modules skipped; "
                    "engine %u ms, heap %u KB; %d relayouts; total %u ms\n",
                    st.scripts_run, st.scripts_failed, st.scripts_blocked, st.scripts_skipped,
                    st.run_ms, st.heap_kb, relayouts, (unsigned)((br_now_us() - j0) / 1000));
            const char *nav = js_navigate(jp);
            if (nav) fprintf(stderr, "js: the page asked to go to %s\n", nav);
            js_close(jp);
            fprintf(stderr, "after scripts: %d frags, page %d px\n", pg.frags, (int)pg.height);
        }
    }
    if (text_out) dump_text(&pg, text_out);

    int h = pg.height < maxh ? (int)pg.height : maxh;
    if (h < 16) h = 16;
    fb_t fb = {malloc((size_t)width * h * 2), width, h, width};
    render_page(&fb, &pg, 0, NULL);
    uint64_t t5 = br_now_us();

    fprintf(stderr, "%s: %u bytes, %d elements, title \"%s\"\n", in, (unsigned)len,
            doc.elements, doc.title ? doc.title : "");
    fprintf(stderr, "parse %u ms, css %u rules in %d sheets %u ms, cascade %u ms, "
            "layout %u ms (%d frags, %d links, page %d px), render %u ms; arena %u KB\n",
            (unsigned)((t1 - t0) / 1000), css.rules, css.sheets_n,
            (unsigned)((t2 - t1) / 1000), (unsigned)((t3 - t2) / 1000),
            (unsigned)((t4 - t3) / 1000), pg.frags, pg.nlinks, (int)pg.height,
            (unsigned)((t5 - t4) / 1000), (unsigned)(doc.arena.total / 1024));

    FILE *f = fopen(out, "wb");
    fprintf(f, "P6\n%d %d\n255\n", width, h);
    for (int i = 0; i < width * h; i++) {
        uint16_t p = fb.px[i];
        unsigned char rgb[3] = {(unsigned char)(((p >> 11) & 31) << 3),
                                (unsigned char)(((p >> 5) & 63) << 2),
                                (unsigned char)((p & 31) << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    layout_free(&pg);
    css_free(&css);
    html_free(&doc);
    free(src);
    return 0;
}
