/*
 * ArgonOS - a private TLSF heap for the JavaScript engine.  See jsheap.c.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef ARGON_JSHEAP_H
#define ARGON_JSHEAP_H

#include <stddef.h>

typedef struct {
    size_t total;   /* bytes the region can hand out                 */
    size_t used;    /* bytes in allocated blocks, headers included   */
    size_t peak;    /* the most `used` has been since the last reset */
    size_t free;    /* bytes in free blocks                          */
    size_t largest; /* the biggest single allocation that would fit  */
} jsheap_stats_t;

int jsheap_init(void *mem, size_t bytes);
void *jsheap_malloc(size_t n);
void *jsheap_realloc(void *p, size_t n);
void jsheap_free(void *p);
size_t jsheap_usable(const void *p);
void jsheap_stats(jsheap_stats_t *s);
void jsheap_reset_peak(void);
int jsheap_owns(const void *p);
size_t jsheap_used(void);
size_t jsheap_peak(void);

#endif
