/*
 * ArgonOS browser - URLs: parse, resolve a relative reference.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_URL_H
#define BROWSER_URL_H

#define URL_MAX 1024

typedef struct {
    char scheme[8];     /* "http", "https", "file", "about" */
    char host[128];
    int port;           /* 0: the scheme's default */
    char path[URL_MAX]; /* from the first '/', query included, fragment not */
} url_t;

int url_parse(url_t *u, const char *s);
/* `ref` against `base` into out (URL_MAX).  Returns 0 or -1. */
int url_resolve(char *out, const char *base, const char *ref);
void url_format(char *out, const url_t *u);

#endif
