/*
 * eUICC - BER-TLV.  See eu_tlv.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "eu_tlv.h"

#include <string.h>

int eu_tlv_head(const uint8_t *p, size_t n, uint32_t *tag, uint32_t *len)
{
    size_t i = 0;
    if (n < 1) {
        return 0;
    }
    uint32_t t = p[i++];
    if ((t & 0x1Fu) == 0x1Fu) {
        for (int more = 1; more != 0;) {
            if (i >= n) {
                return 0;
            }
            if (i >= 3) {
                return -1;
            }
            more = p[i] & 0x80;
            t = (t << 8) | p[i++];
        }
    }
    if (i >= n) {
        return 0;
    }
    uint32_t l = p[i++];
    if (l >= 0x80u) {
        const uint32_t k = l & 0x7Fu;
        if (k == 0 || k > 3) {
            return -1;
        }
        if (n - i < k) {
            return 0;
        }
        l = 0;
        for (uint32_t j = 0; j < k; j++) {
            l = (l << 8) | p[i++];
        }
    }
    *tag = t;
    *len = l;
    return (int)i;
}

int eu_tlv_next(const uint8_t **p, const uint8_t *end, eu_tlv_t *t)
{
    if (*p >= end) {
        return 0;
    }
    const size_t n = (size_t)(end - *p);
    const int    h = eu_tlv_head(*p, n, &t->tag, &t->len);
    if (h <= 0 || t->len > n - (size_t)h) {
        return -1;
    }
    t->all = *p;
    t->v = *p + h;
    t->all_len = (uint32_t)h + t->len;
    *p += t->all_len;
    return 1;
}

bool eu_tlv_find(const uint8_t *v, size_t n, uint32_t tag, eu_tlv_t *t)
{
    const uint8_t *p = v, *end = v + n;
    while (eu_tlv_next(&p, end, t) == 1) {
        if (t->tag == tag) {
            return true;
        }
    }
    return false;
}

bool eu_tlv_only(const uint8_t *p, size_t n, uint32_t tag, eu_tlv_t *t)
{
    const uint8_t *q = p;
    return eu_tlv_next(&q, p + n, t) == 1 && t->tag == tag && q == p + n;
}

bool eu_tlv_uint(const eu_tlv_t *t, uint32_t *out)
{
    const uint8_t *p = t->v;
    uint32_t       n = t->len, v = 0;
    if (n == 0 || (p[0] & 0x80) != 0) {
        return false; /* negative */
    }
    while (n > 1 && *p == 0) {
        p++;
        n--;
    }
    if (n > 4) {
        return false;
    }
    while (n-- > 0) {
        v = (v << 8) | *p++;
    }
    *out = v;
    return true;
}

static uint32_t tag_size(uint32_t tag)
{
    return tag > 0xFFFFu ? 3u : tag > 0xFFu ? 2u : 1u;
}

static uint32_t len_size(uint32_t len)
{
    return len < 0x80u ? 1u : len < 0x100u ? 2u : len < 0x10000u ? 3u : 4u;
}

uint32_t eu_tlv_head_size(uint32_t tag, uint32_t len)
{
    return tag_size(tag) + len_size(len);
}

void eu_w_init(eu_w_t *w, uint8_t *b, uint32_t cap)
{
    w->b = b;
    w->cap = cap;
    w->n = 0;
    w->bad = false;
}

void eu_w_raw(eu_w_t *w, const void *p, uint32_t n)
{
    if (w->bad || n > w->cap - w->n) {
        w->bad = true;
        return;
    }
    if (n > 0) {
        memcpy(w->b + w->n, p, n);
    }
    w->n += n;
}

static uint32_t put_head(uint8_t *h, uint32_t tag, uint32_t len)
{
    uint32_t       i = 0;
    const uint32_t ls = len_size(len);
    for (uint32_t k = tag_size(tag); k-- > 0;) {
        h[i++] = (uint8_t)(tag >> (8 * k));
    }
    if (ls > 1) {
        h[i++] = (uint8_t)(0x80u | (ls - 1));
    }
    for (uint32_t k = ls > 1 ? ls - 1 : 1; k-- > 0;) {
        h[i++] = (uint8_t)(len >> (8 * k));
    }
    return i;
}

void eu_w_head(eu_w_t *w, uint32_t tag, uint32_t len)
{
    uint8_t h[8];
    eu_w_raw(w, h, put_head(h, tag, len));
}

void eu_w_tlv(eu_w_t *w, uint32_t tag, const void *v, uint32_t n)
{
    eu_w_head(w, tag, n);
    eu_w_raw(w, v, n);
}

void eu_w_uint(eu_w_t *w, uint32_t tag, uint32_t v)
{
    uint8_t  b[5] = {0, (uint8_t)(v >> 24), (uint8_t)(v >> 16),
                     (uint8_t)(v >> 8), (uint8_t)v};
    uint32_t i = 0;
    while (i < 4 && b[i] == 0 && (b[i + 1] & 0x80) == 0) {
        i++;
    }
    eu_w_tlv(w, tag, b + i, 5 - i);
}

uint32_t eu_w_open(eu_w_t *w)
{
    return w->n;
}

void eu_w_close(eu_w_t *w, uint32_t tag, uint32_t mark)
{
    uint8_t        h[8];
    const uint32_t len = w->n - mark;
    const uint32_t k = put_head(h, tag, len);
    if (w->bad || k > w->cap - w->n) {
        w->bad = true;
        return;
    }
    memmove(w->b + mark + k, w->b + mark, len);
    memcpy(w->b + mark, h, k);
    w->n += k;
}
