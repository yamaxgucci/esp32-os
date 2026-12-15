/*
 * ArgonOS browser - HTTP/1.1 client on the board.  See net.h.
 *
 * Where the time went (24 Nov 2026, ru.wikipedia.org from the 2.8B): a TLS
 * handshake is ~2.1 s and the body ~95 KB/s, and a page is its HTML plus a
 * few stylesheets from the same host.  So:
 *
 *  - one connection is kept open and used again for the next request to the
 *    same scheme://host:port (HTTP/1.1 keep-alive).  That needs the end of
 *    each answer found from the answer itself - Content-Length, or the last
 *    chunk - rather than from the server closing.  A kept connection the
 *    server has since dropped answers nothing at all; the request then goes
 *    once more over a fresh one.
 *  - bodies are asked for gzipped and inflated here (miniz's tinfl): HTML and
 *    CSS shrink four to six times, and inflating is far quicker than the air.
 *
 * https needs the kernel's TLS socket (net->tls_connect, ABI 0.76); a firmware
 * without it says so instead of quietly asking over plain HTTP.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "net.h"
#include "br.h"

#include <argon/argon.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "miniz_tinfl.h"

#define UA "Mozilla/5.0 (Linux; Android 10; ArgonOS) AppleWebKit/537.36 " \
           "(KHTML, like Gecko) Chrome/120.0 Mobile Safari/537.36"
#define IDLE_MS 15000

int net_has_tls(void)
{
#ifdef BROWSER_HAVE_TLS
    return g_ag_api->net && AG_GET(g_ag_api->net, tls_connect) != NULL;
#else
    return 0;
#endif
}

static int ci_prefix(const char *s, const char *p)
{
    for (; *p; s++, p++) {
        char a = *s, b = *p;
        if (a >= 'A' && a <= 'Z') a += 32;
        if (a != b) return 0;
    }
    return 1;
}

static int ci_contains(const char *s, size_t n, const char *p)
{
    size_t pl = strlen(p);
    for (size_t i = 0; i + pl <= n; i++)
        if (ci_prefix(s + i, p)) return 1;
    return 0;
}

/* ---- the kept connection ------------------------------------------------ */

static struct {
    int open;
    ag_handle_t h;
    char scheme[8];
    char host[256];
    int port;
} s_conn;

void net_close_idle(void)
{
    if (s_conn.open) ag_net_close(s_conn.h);
    s_conn.open = 0;
}

static ag_handle_t open_conn(const url_t *u, int port, char *err)
{
    int tls = strcmp(u->scheme, "https") == 0;
    if (tls) {
#ifdef BROWSER_HAVE_TLS
        if (net_has_tls()) {
            ag_handle_t h = AG_GET(g_ag_api->net, tls_connect)(u->host, (uint16_t)port, 15000);
            if ((int32_t)h < 0) snprintf(err, 128, "TLS: no connection to %s (%d)", u->host, (int)(int32_t)h);
            return h;
        }
#endif
        snprintf(err, 128, "https needs firmware with TLS for applications (ABI 0.76)");
        return (ag_handle_t)-1;
    }
    uint32_t addr = 0;
    if (!g_ag_api->net || !g_ag_api->net->resolve ||
        g_ag_api->net->resolve(u->host, &addr) != AG_OK) {
        snprintf(err, 128, "no address for %s", u->host);
        return (ag_handle_t)-1;
    }
    ag_handle_t h = ag_tcp_connect(addr, (uint16_t)port, 10000);
    if ((int32_t)h < 0) {
        snprintf(err, 128, "no connection to %s:%d", u->host, port);
        return h;
    }
    if (g_ag_api->net->set_nonblock) g_ag_api->net->set_nonblock(h, true);
    return h;
}

/* The connection for u: the kept one when it goes to the same place. */
static ag_handle_t get_conn(const url_t *u, char *err, int *reused, unsigned *conn_ms)
{
    int port = u->port ? u->port : (strcmp(u->scheme, "https") == 0 ? 443 : 80);
    *conn_ms = 0;
    if (s_conn.open && s_conn.port == port && strcmp(s_conn.scheme, u->scheme) == 0 &&
        strcmp(s_conn.host, u->host) == 0) {
        *reused = 1;
        return s_conn.h;
    }
    net_close_idle();
    *reused = 0;
    uint64_t t = br_now_us();
    ag_handle_t h = open_conn(u, port, err);
    *conn_ms = (unsigned)((br_now_us() - t) / 1000u);
    if ((int32_t)h < 0) return h;
    s_conn.open = 1;
    s_conn.h = h;
    s_conn.port = port;
    snprintf(s_conn.scheme, sizeof s_conn.scheme, "%s", u->scheme);
    snprintf(s_conn.host, sizeof s_conn.host, "%s", u->host);
    return h;
}

/* ---- one answer --------------------------------------------------------- */

typedef struct {
    char *b;            /* header + body as it came */
    size_t n, cap;
    size_t hdr;         /* header length including the blank line, 0 = not yet */
    long clen;          /* Content-Length, -1 = none */
    int chunked;
    int keep;           /* the connection may carry the next request */
    int gzip;
    size_t chunk_pos;   /* chunked: where the next chunk-size line starts */
    int done;
} answer_t;

static int grow(answer_t *a, size_t need, size_t max)
{
    if (need <= a->cap) return 0;
    if (a->cap >= max) return -1;
    size_t nc = a->cap ? a->cap : 16384;
    while (nc < need) nc *= 2;
    if (nc > max) nc = max;
    char *nb = (char *)br_realloc(a->b, nc + 1);
    if (!nb) return -1;
    a->b = nb;
    a->cap = nc;
    return 0;
}

static void parse_header(answer_t *a, int status)
{
    a->clen = -1;
    a->keep = 1;        /* HTTP/1.1 default */
    if (strncmp(a->b, "HTTP/1.0", 8) == 0) a->keep = 0;
    for (char *line = strchr(a->b, '\n'); line && line < a->b + a->hdr; line = strchr(line, '\n')) {
        line++;
        char *eol = strpbrk(line, "\r\n");
        size_t ll = eol ? (size_t)(eol - line) : strlen(line);
        if (ci_prefix(line, "content-length:")) a->clen = strtol(line + 15, NULL, 10);
        else if (ci_prefix(line, "transfer-encoding:") && ci_contains(line, ll, "chunked")) a->chunked = 1;
        else if (ci_prefix(line, "connection:") && ci_contains(line, ll, "close")) a->keep = 0;
        else if (ci_prefix(line, "content-encoding:") && ci_contains(line, ll, "gzip")) a->gzip = 1;
        if (!eol) break;
    }
    if (a->chunked) a->clen = -1;
    if (status == 204 || status == 304 || (status >= 100 && status < 200)) a->clen = 0;
    if (a->clen < 0 && !a->chunked) a->keep = 0;   /* ends only when the server closes */
    a->chunk_pos = a->hdr;
}

/* Chunked: walk the chunk-size lines that have fully arrived; done at "0". */
static void walk_chunks(answer_t *a)
{
    for (;;) {
        char *p = a->b + a->chunk_pos, *end = a->b + a->n;
        char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) return;
        unsigned long sz = strtoul(p, NULL, 16);
        if (sz == 0) {
            /* the last chunk, then trailers up to a blank line */
            char *q = nl + 1;
            for (;;) {
                char *n2 = memchr(q, '\n', (size_t)(end - q));
                if (!n2) return;
                if (n2 == q || (n2 == q + 1 && *q == '\r')) { a->done = 1; return; }
                q = n2 + 1;
            }
        }
        size_t next = (size_t)(nl + 1 - a->b) + sz;
        if (next + 2 > a->n) return;            /* data + CRLF not here yet */
        if (a->b[next] == '\r') next++;
        if (a->b[next] == '\n') next++;
        a->chunk_pos = next;
    }
}

static unsigned s_first_ms, s_reads;

/* Read one whole answer.  Returns 0 with a->done or a body cut at max;
 * -1 when nothing at all came (the caller may try a fresh connection). */
static int read_answer(ag_handle_t h, answer_t *a, size_t max, int *status, char *err)
{
    uint64_t t0 = br_now_us(), last = t0;
    s_first_ms = 0;
    s_reads = 0;
    for (;;) {
        if (grow(a, a->n + 8192, max)) {
            if (a->n >= a->cap) { a->keep = 0; break; }   /* cut at max */
        }
        int32_t r = ag_net_recv(h, a->b + a->n, a->cap - a->n);
        if (r > 0) {
            if (a->n == 0) s_first_ms = (unsigned)((br_now_us() - t0) / 1000u);
            s_reads++;
            a->n += (size_t)r;
            a->b[a->n] = 0;
            last = br_now_us();
            if (!a->hdr) {
                char *e = strstr(a->b, "\r\n\r\n");
                size_t hl = 4;
                if (!e) { e = strstr(a->b, "\n\n"); hl = 2; }
                if (!e) continue;
                if (strncmp(a->b, "HTTP/", 5) != 0) {
                    snprintf(err, 128, "not an HTTP answer");
                    a->keep = 0;
                    return 0;
                }
                a->hdr = (size_t)(e - a->b) + hl;
                *status = atoi(strchr(a->b, ' ') ? strchr(a->b, ' ') + 1 : a->b);
                parse_header(a, *status);
                if (a->clen >= 0 && grow(a, a->hdr + (size_t)a->clen, max) && a->cap < a->hdr + (size_t)a->clen)
                    a->keep = 0;
            }
            if (a->clen >= 0 && a->n >= a->hdr + (size_t)a->clen) { a->done = 1; break; }
            if (a->chunked) { walk_chunks(a); if (a->done) break; }
            continue;
        }
        if (r == 0 || r != -AG_EAGAIN) {        /* closed, or reset */
            a->keep = 0;
            if (a->n == 0) return -1;
            if (a->hdr && !a->chunked && a->clen < 0) a->done = 1;   /* ends at close */
            break;
        }
        if (br_now_us() - last > (uint64_t)IDLE_MS * 1000u) {
            snprintf(err, 128, "the server stopped sending");
            a->keep = 0;
            if (a->n == 0) return -1;
            break;
        }
        ag_delay(2);
    }
    return 0;
}

static size_t dechunk(char *b, size_t n)
{
    size_t in = 0, out = 0;
    while (in < n) {
        size_t sz = strtoul(b + in, NULL, 16);
        char *nl = memchr(b + in, '\n', n - in);
        if (!nl) break;
        in = (size_t)(nl - b) + 1;
        if (sz == 0) break;
        if (in + sz > n) sz = n - in;
        memmove(b + out, b + in, sz);
        out += sz;
        in += sz;
        if (in < n && b[in] == '\r') in++;
        if (in < n && b[in] == '\n') in++;
    }
    b[out] = 0;
    return out;
}

/* gzip member -> a new buffer, at most max bytes.  NULL when it is not gzip
 * or does not inflate; then the caller keeps what came. */
static char *gunzip(const unsigned char *g, size_t n, size_t max, size_t *out_len)
{
    if (n < 18 || g[0] != 0x1f || g[1] != 0x8b || g[2] != 8) return NULL;
    unsigned flg = g[3];
    size_t p = 10;
    if (flg & 4) { if (p + 2 > n) return NULL; p += 2 + (size_t)(g[p] | g[p + 1] << 8); }
    if (flg & 8) { while (p < n && g[p]) p++; p++; }
    if (flg & 16) { while (p < n && g[p]) p++; p++; }
    if (flg & 2) p += 2;
    if (p + 8 > n) return NULL;
    size_t isize = (size_t)g[n - 4] | (size_t)g[n - 3] << 8 | (size_t)g[n - 2] << 16 | (size_t)g[n - 1] << 24;
    size_t cap = isize ? isize : n * 4;
    if (cap > max) cap = max;
    char *out = (char *)br_malloc(cap + 1);
    tinfl_decompressor *d = (tinfl_decompressor *)br_malloc(sizeof *d);
    if (!out || !d) { br_free(out); br_free(d); return NULL; }
    tinfl_init(d);
    size_t in_sz = n - p, out_sz = cap;
    tinfl_status st = tinfl_decompress(d, g + p, &in_sz, (mz_uint8 *)out, (mz_uint8 *)out,
                                       &out_sz, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    br_free(d);
    if (st < 0 && out_sz == 0) { br_free(out); return NULL; }
    out[out_sz] = 0;            /* TINFL_STATUS_HAS_MORE_OUTPUT: cut at max */
    *out_len = out_sz;
    return out;
}

int http_get(const char *url, http_resp_t *r, size_t max_body)
{
    memset(r, 0, sizeof *r);
    snprintf(r->url, sizeof r->url, "%s", url);
    uint64_t t0 = br_now_us();
    for (int hop = 0; hop < 6; hop++) {
        url_t u;
        if (url_parse(&u, r->url) || !u.host[0]) {
            snprintf(r->err, sizeof r->err, "not an address: %.80s", r->url);
            return -1;
        }
        char req[URL_MAX + 512];
        int qn = snprintf(req, sizeof req,
                          "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " UA "\r\n"
                          "Accept: text/html,text/css,*/*;q=0.8\r\n"
                          "Accept-Encoding: gzip\r\n"
                          "Accept-Language: ru,en;q=0.8\r\nConnection: keep-alive\r\n\r\n",
                          u.path, u.host);
        answer_t a;
        int status = 0, reused = 0;
        unsigned conn_ms = 0;
        uint64_t tr = 0;
        for (int attempt = 0; attempt < 2; attempt++) {
            r->err[0] = 0;
            ag_handle_t h = get_conn(&u, r->err, &reused, &conn_ms);
            if ((int32_t)h < 0) return -1;
            int32_t sent = 0;
            uint64_t ts = br_now_us();
            while (sent < qn) {
                int32_t w = ag_net_send(h, req + sent, (size_t)(qn - sent));
                if (w > 0) sent += w;
                else if (w == -AG_EAGAIN && br_now_us() - ts < 10000000u) ag_delay(2);
                else break;
            }
            memset(&a, 0, sizeof a);
            tr = br_now_us();
            int rc = sent == qn ? read_answer(h, &a, max_body + 16384, &status, r->err) : -1;
            if (rc == 0) break;
            br_free(a.b);
            a.b = NULL;
            net_close_idle();
            if (!reused) break;     /* a fresh connection that says nothing: give up */
        }
        unsigned recv_ms = (unsigned)((br_now_us() - tr) / 1000u);
        if (!a.b || !a.hdr) {
            if (!a.keep) net_close_idle();
            br_free(a.b);
            if (!r->err[0]) snprintf(r->err, sizeof r->err, "no answer from %s", u.host);
            return -1;
        }
        if (!a.keep) net_close_idle();
        ag_printf("net: %s %s conn %u ms, first byte %u ms, body %u ms (%u KB%s, %u reads)\n",
                  u.host, reused ? "kept" : "new", conn_ms, s_first_ms, recv_ms,
                  (unsigned)(a.n / 1024), a.gzip ? " gz" : "", s_reads);

        char *buf = a.b;
        size_t n = a.n;
        r->status = status;
        buf[a.hdr - 1] = 0;                     /* header as one string */
        char location[URL_MAX] = "";
        for (char *line = strchr(buf, '\n'); line && *line; line = strchr(line, '\n')) {
            line++;
            char *eol = strpbrk(line, "\r\n");
            size_t ll = eol ? (size_t)(eol - line) : strlen(line);
            if (ci_prefix(line, "location:")) {
                const char *v = line + 9;
                while (*v == ' ') v++;
                size_t vl = ll - (size_t)(v - line);
                if (vl >= sizeof location) vl = sizeof location - 1;
                memcpy(location, v, vl);
                location[vl] = 0;
            } else if (ci_prefix(line, "content-type:")) {
                const char *v = line + 13;
                while (*v == ' ') v++;
                size_t i = 0;
                while (i < sizeof r->type - 1 && v[i] && v[i] != ';' && v[i] != '\r' && v[i] != '\n') {
                    char c = v[i];
                    r->type[i++] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
                }
                r->type[i] = 0;
                const char *cs = strstr(v, "charset=");
                if (cs && cs < line + ll) {
                    cs += 8;
                    size_t k = 0;
                    while (k < sizeof r->charset - 1 && cs[k] && cs[k] != ';' && cs[k] != '\r' &&
                           cs[k] != '\n' && cs[k] != '"') {
                        char c = cs[k];
                        r->charset[k++] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
                    }
                    r->charset[k] = 0;
                }
            }
            if (!eol) break;
        }
        if (status >= 300 && status < 400 && location[0]) {
            char next[URL_MAX];
            if (url_resolve(next, r->url, location) == 0) {
                snprintf(r->url, sizeof r->url, "%s", next);
                br_free(buf);
                continue;
            }
        }
        size_t bl = n - a.hdr;
        memmove(buf, buf + a.hdr, bl);
        buf[bl] = 0;
        if (a.chunked) bl = dechunk(buf, bl);
        if (a.gzip) {
            size_t ol = 0;
            uint64_t tz = br_now_us();
            char *plain = gunzip((const unsigned char *)buf, bl, max_body, &ol);
            if (plain) {
                ag_printf("net: gunzip %u -> %u KB in %u ms\n", (unsigned)(bl / 1024),
                          (unsigned)(ol / 1024), (unsigned)((br_now_us() - tz) / 1000u));
                br_free(buf);
                buf = plain;
                bl = ol;
            } else {
                snprintf(r->err, sizeof r->err, "the gzipped answer did not inflate");
                br_free(buf);
                return -1;
            }
        }
        r->body = buf;
        r->len = bl;
        r->ms = (unsigned)((br_now_us() - t0) / 1000u);
        return 0;
    }
    snprintf(r->err, sizeof r->err, "too many redirects");
    return -1;
}

void http_free(http_resp_t *r)
{
    br_free(r->body);
    r->body = NULL;
}
