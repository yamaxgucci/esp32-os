/*
 * ArgonOS browser - URLs.  See url.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "url.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void lower(char *s)
{
    for (; *s; s++) if (*s >= 'A' && *s <= 'Z') *s += 32;
}

int url_parse(url_t *u, const char *s)
{
    memset(u, 0, sizeof *u);
    while (*s == ' ') s++;
    const char *colon = strstr(s, "://");
    if (!colon) {
        /* "example.com/x": http by default */
        strcpy(u->scheme, "http");
    } else {
        size_t n = (size_t)(colon - s);
        if (n >= sizeof u->scheme) return -1;
        memcpy(u->scheme, s, n);
        u->scheme[n] = 0;
        lower(u->scheme);
        s = colon + 3;
    }
    const char *h = s;
    while (*s && *s != '/' && *s != '?' && *s != '#') s++;
    size_t hl = (size_t)(s - h);
    /* user:pass@ is dropped */
    const char *at = memchr(h, '@', hl);
    if (at) { hl -= (size_t)(at + 1 - h); h = at + 1; }
    if (hl >= sizeof u->host) return -1;
    memcpy(u->host, h, hl);
    u->host[hl] = 0;
    char *pc = strrchr(u->host, ':');
    if (pc && !strchr(u->host, ']')) {
        u->port = atoi(pc + 1);
        *pc = 0;
    }
    lower(u->host);
    const char *path = *s ? s : "/";
    if (*path == '?') {
        snprintf(u->path, sizeof u->path, "/%s", path);
    } else {
        snprintf(u->path, sizeof u->path, "%s", path);
    }
    char *frag = strchr(u->path, '#');
    if (frag) *frag = 0;
    if (!u->path[0]) strcpy(u->path, "/");
    return 0;
}

void url_format(char *out, const url_t *u)
{
    int def = (u->port == 0) || (!strcmp(u->scheme, "http") && u->port == 80) ||
              (!strcmp(u->scheme, "https") && u->port == 443);
    if (def) snprintf(out, URL_MAX, "%s://%s%s", u->scheme, u->host, u->path);
    else snprintf(out, URL_MAX, "%s://%s:%d%s", u->scheme, u->host, u->port, u->path);
}

/* Remove "." and ".." segments, in place. */
static void dot_segments(char *path)
{
    char out[URL_MAX];
    char *q = strchr(path, '?');
    char query[URL_MAX] = "";
    if (q) {
        snprintf(query, sizeof query, "%s", q);
        *q = 0;
    }
    size_t o = 0;
    const char *p = path;
    while (*p) {
        if (p[0] == '/' && p[1] == '.' && (p[2] == '/' || !p[2])) {
            p += 2;
            if (!*p) { out[o++] = '/'; }
            continue;
        }
        if (p[0] == '/' && p[1] == '.' && p[2] == '.' && (p[3] == '/' || !p[3])) {
            p += 3;
            while (o > 0 && out[o - 1] != '/') o--;
            if (o > 0) o--;
            if (!*p) out[o++] = '/';
            continue;
        }
        if (o + 1 < sizeof out) out[o++] = *p;
        p++;
    }
    out[o] = 0;
    if (!out[0]) strcpy(out, "/");
    snprintf(path, URL_MAX, "%s%s", out, query);
}

int url_resolve(char *out, const char *base, const char *ref)
{
    while (*ref == ' ' || *ref == '\n' || *ref == '\t') ref++;
    url_t b;
    if (url_parse(&b, base)) return -1;
    if (strstr(ref, "://") && (size_t)(strstr(ref, "://") - ref) < 8) {
        url_t r;
        if (url_parse(&r, ref)) return -1;
        url_format(out, &r);
        return 0;
    }
    if (ref[0] == '/' && ref[1] == '/') {
        char tmp[URL_MAX];
        snprintf(tmp, sizeof tmp, "%s:%s", b.scheme, ref);
        url_t r;
        if (url_parse(&r, tmp)) return -1;
        url_format(out, &r);
        return 0;
    }
    if (ref[0] == '#' || ref[0] == 0) {
        url_format(out, &b);
        return 0;
    }
    if (!strncmp(ref, "javascript:", 11) || !strncmp(ref, "mailto:", 7) ||
        !strncmp(ref, "tel:", 4) || !strncmp(ref, "data:", 5)) {
        return -1;
    }
    char path[URL_MAX];
    if (ref[0] == '/') {
        snprintf(path, sizeof path, "%s", ref);
    } else if (ref[0] == '?') {
        char *q = strchr(b.path, '?');
        if (q) *q = 0;
        snprintf(path, sizeof path, "%s%s", b.path, ref);
    } else {
        char dir[URL_MAX];
        snprintf(dir, sizeof dir, "%s", b.path);
        char *q = strchr(dir, '?');
        if (q) *q = 0;
        char *slash = strrchr(dir, '/');
        if (slash) slash[1] = 0;
        else strcpy(dir, "/");
        snprintf(path, sizeof path, "%s%s", dir, ref);
    }
    char *frag = strchr(path, '#');
    if (frag) *frag = 0;
    dot_segments(path);
    snprintf(b.path, sizeof b.path, "%s", path);
    url_format(out, &b);
    return 0;
}
