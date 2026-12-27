/*
 * eUICC - BER-TLV, the way SGP.22 uses it: read without copying, write
 * minimal DER.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef EU_TLV_H
#define EU_TLV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t       tag;   /* as written: 0x30, 0x5F37, 0xBF38 */
    const uint8_t *v;     /* the value */
    uint32_t       len;
    const uint8_t *all;   /* tag, length and value */
    uint32_t       all_len;
} eu_tlv_t;

/*
 * The tag and the length alone, the value need not be there.  Returns how many
 * bytes they take, 0 when more bytes are needed, -1 when this is no TLV: a tag
 * over three bytes, a length over three, or an indefinite one.
 */
int eu_tlv_head(const uint8_t *p, size_t n, uint32_t *tag, uint32_t *len);

/* The next whole TLV of *p..end: 1 and *p moved past it, 0 at the end, -1 when
 * what is there is not one or does not fit. */
int eu_tlv_next(const uint8_t **p, const uint8_t *end, eu_tlv_t *t);

/* The first `tag` among the TLVs of v..v+n. */
bool eu_tlv_find(const uint8_t *v, size_t n, uint32_t tag, eu_tlv_t *t);

/* Exactly one TLV with this tag and nothing after it. */
bool eu_tlv_only(const uint8_t *p, size_t n, uint32_t tag, eu_tlv_t *t);

/* An unsigned integer of at most four significant bytes. */
bool eu_tlv_uint(const eu_tlv_t *t, uint32_t *out);

/* How many bytes tag and length take in front of `len` bytes of value. */
uint32_t eu_tlv_head_size(uint32_t tag, uint32_t len);

/* ---- writing ------------------------------------------------------------ */

typedef struct {
    uint8_t *b;
    uint32_t cap, n;
    bool     bad; /* did not fit: everything after is ignored */
} eu_w_t;

void     eu_w_init(eu_w_t *w, uint8_t *b, uint32_t cap);
void     eu_w_raw(eu_w_t *w, const void *p, uint32_t n);
void     eu_w_head(eu_w_t *w, uint32_t tag, uint32_t len);
void     eu_w_tlv(eu_w_t *w, uint32_t tag, const void *v, uint32_t n);
void     eu_w_uint(eu_w_t *w, uint32_t tag, uint32_t v); /* a DER INTEGER */
/* A constructed one: what is written between open and close is inside it. */
uint32_t eu_w_open(eu_w_t *w);
void     eu_w_close(eu_w_t *w, uint32_t tag, uint32_t mark);

#endif /* EU_TLV_H */
