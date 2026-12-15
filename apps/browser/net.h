/*
 * ArgonOS browser - fetching: HTTP/1.1 over the system's sockets.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_NET_H
#define BROWSER_NET_H

#include <stddef.h>
#include "url.h"

typedef struct {
    int status;              /* last HTTP status, 0 if no answer */
    char *body;              /* NUL-terminated, br_malloc'd */
    size_t len;
    char url[URL_MAX];       /* after redirects */
    char type[64];           /* Content-Type without parameters */
    char charset[24];
    char err[128];           /* why it failed, for the screen */
    unsigned ms;             /* time taken */
} http_resp_t;

/* GET url (following up to 5 redirects); body at most max_body bytes.
 * Returns 0 when a body arrived (whatever the status), -1 otherwise. */
int http_get(const char *url, http_resp_t *r, size_t max_body);
void http_free(http_resp_t *r);
int net_has_tls(void);
/* The connection kept for the next request, closed (on leaving). */
void net_close_idle(void);

#endif
