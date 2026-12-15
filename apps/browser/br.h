/*
 * ArgonOS browser - what the portable core needs from its platform.
 *
 * The core (html, css, layout, render) is plain C and builds both into the
 * .AXE and on the PC; the platform file (browser.c on the board, host/
 * brhost.c on the PC) supplies these.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef BROWSER_BR_H
#define BROWSER_BR_H

#include <stddef.h>
#include <stdint.h>

void *br_malloc(size_t n);
void *br_realloc(void *p, size_t n);
void br_free(void *p);
size_t br_usable(const void *p);   /* what a block really holds (the engine asks) */
uint64_t br_now_us(void);
void br_log(const char *fmt, ...);

#endif
