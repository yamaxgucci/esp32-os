/*
 * Randomized test of jsheap: every live block is filled with a pattern
 * derived from its slot and checked before it is freed or resized; the
 * region is drained at the end and must come back as one block.
 *
 *   gcc -O1 apps/jsbench/jsheap.c apps/jsbench/jsheap_test.c -o jsheap_test
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "jsheap.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOTS 4000
static void *ptr[SLOTS];
static size_t len[SLOTS];
static uint32_t rng = 12345;

static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static void fill(int i)
{
    uint8_t *p = ptr[i];
    for (size_t k = 0; k < len[i]; k++) {
        p[k] = (uint8_t)(i * 31 + k);
    }
}

static int check(int i)
{
    uint8_t *p = ptr[i];
    for (size_t k = 0; k < len[i]; k++) {
        if (p[k] != (uint8_t)(i * 31 + k)) {
            printf("slot %d corrupt at %u of %u\n", i, (unsigned)k, (unsigned)len[i]);
            return 1;
        }
    }
    if (((uintptr_t)p & 7) != 0) {
        printf("slot %d misaligned %p\n", i, (void *)p);
        return 1;
    }
    return 0;
}

static size_t pick(void)
{
    uint32_t r = rnd() % 100;
    if (r < 70) return 1 + rnd() % 64;
    if (r < 95) return 1 + rnd() % 600;
    return 1 + rnd() % 40000;
}

int main(void)
{
    size_t region = 8u << 20;
    void *mem = malloc(region + 3);
    if (jsheap_init((uint8_t *)mem + 3, region)) {
        printf("init failed\n");
        return 1;
    }
    jsheap_stats_t st0;
    jsheap_stats(&st0);
    long ops = 0, fails = 0;
    for (int round = 0; round < 2000000; round++) {
        int i = (int)(rnd() % SLOTS);
        uint32_t op = rnd() % 10;
        if (ptr[i] == NULL) {
            len[i] = pick();
            ptr[i] = jsheap_malloc(len[i]);
            if (ptr[i] == NULL) {
                fails++;
                continue;
            }
            fill(i);
        } else if (op < 4) {
            if (check(i)) return 1;
            jsheap_free(ptr[i]);
            ptr[i] = NULL;
        } else if (op < 7) {
            if (check(i)) return 1;
            size_t n = pick();
            void *q = jsheap_realloc(ptr[i], n);
            if (q == NULL) {
                fails++;
                continue;
            }
            size_t keep = n < len[i] ? n : len[i];
            ptr[i] = q;
            /* the kept prefix must have survived the move */
            size_t old = len[i];
            len[i] = keep;
            if (check(i)) {
                printf("realloc %u -> %u lost data\n", (unsigned)old, (unsigned)n);
                return 1;
            }
            len[i] = n;
            fill(i);
        } else {
            if (check(i)) return 1;
            if (jsheap_usable(ptr[i]) < len[i]) {
                printf("usable too small\n");
                return 1;
            }
        }
        ops++;
    }
    jsheap_stats_t st;
    jsheap_stats(&st);
    printf("ops %ld, out-of-memory %ld, used %u, peak %u, free %u, largest %u\n",
           ops, fails, (unsigned)st.used, (unsigned)st.peak, (unsigned)st.free,
           (unsigned)st.largest);
    for (int i = 0; i < SLOTS; i++) {
        if (ptr[i]) {
            if (check(i)) return 1;
            jsheap_free(ptr[i]);
        }
    }
    jsheap_stats(&st);
    printf("drained: used %u, free %u, largest %u (initially %u)\n",
           (unsigned)st.used, (unsigned)st.free, (unsigned)st.largest,
           (unsigned)st0.largest);
    if (st.used != 0 || st.largest != st0.largest) {
        printf("FAIL: the region did not come back whole\n");
        return 1;
    }
    printf("OK\n");
    return 0;
}
