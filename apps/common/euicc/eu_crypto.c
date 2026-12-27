/*
 * eUICC - the arithmetic.  See eu_crypto.h.
 *
 * AES here is a table of 256 bytes each way and no more: a profile is twelve
 * kilobytes, and the flash it is written to is the slower of the two.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "eu_crypto.h"

#include <string.h>

#include "p256-m.h"

static bool (*s_fill)(void *buf, size_t len);

void eu_random_source(bool (*fill)(void *buf, size_t len))
{
    s_fill = fill;
}

bool eu_random(void *buf, size_t len)
{
    return s_fill != NULL && s_fill(buf, len);
}

/* What p256-m asks for. */
int p256_generate_random(uint8_t *output, unsigned output_size)
{
    return eu_random(output, output_size) ? 0 : -1;
}

void eu_wipe(void *p, size_t n)
{
    volatile uint8_t *q = p;
    while (n-- > 0) {
        *q++ = 0;
    }
}

bool eu_same(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a, *y = b;
    uint8_t        d = 0;
    while (n-- > 0) {
        d |= (uint8_t)(*x++ ^ *y++);
    }
    return d == 0;
}

/* ---- AES-128, FIPS 197 -------------------------------------------------- */

static const uint8_t SBOX[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b,
    0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0,
    0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26,
    0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2,
    0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0,
    0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed,
    0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f,
    0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5,
    0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec,
    0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14,
    0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c,
    0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d,
    0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f,
    0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e,
    0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11,
    0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f,
    0xb0, 0x54, 0xbb, 0x16,
};

/* The other direction is the same table read backwards; made once, on first
 * use, because a constant nobody checks is a constant that can be wrong. */
static uint8_t s_inv[256];

static uint8_t xt(uint8_t x)
{
    return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1Bu));
}

static uint32_t subw(uint32_t w)
{
    return (uint32_t)SBOX[w >> 24] << 24 |
           (uint32_t)SBOX[(w >> 16) & 255u] << 16 |
           (uint32_t)SBOX[(w >> 8) & 255u] << 8 | SBOX[w & 255u];
}

void eu_aes_key(eu_aes_t *a, const uint8_t key[16])
{
    uint8_t rc = 1;
    for (int i = 0; i < 4; i++) {
        a->rk[i] = (uint32_t)key[4 * i] << 24 | (uint32_t)key[4 * i + 1] << 16 |
                   (uint32_t)key[4 * i + 2] << 8 | key[4 * i + 3];
    }
    for (int i = 4; i < 44; i++) {
        uint32_t t = a->rk[i - 1];
        if (i % 4 == 0) {
            t = subw(t << 8 | t >> 24) ^ (uint32_t)rc << 24;
            rc = xt(rc);
        }
        a->rk[i] = a->rk[i - 4] ^ t;
    }
    if (s_inv[SBOX[1]] != 1) {
        for (int i = 0; i < 256; i++) {
            s_inv[SBOX[i]] = (uint8_t)i;
        }
    }
}

static void add_key(uint8_t s[16], const uint32_t *k)
{
    for (int c = 0; c < 4; c++) {
        s[4 * c] ^= (uint8_t)(k[c] >> 24);
        s[4 * c + 1] ^= (uint8_t)(k[c] >> 16);
        s[4 * c + 2] ^= (uint8_t)(k[c] >> 8);
        s[4 * c + 3] ^= (uint8_t)k[c];
    }
}

void eu_aes_enc(const eu_aes_t *a, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16], t[16];
    memcpy(s, in, 16);
    add_key(s, a->rk);
    for (int r = 1; r <= 10; r++) {
        for (int i = 0; i < 16; i++) { /* SubBytes and ShiftRows */
            t[i] = SBOX[s[(i + 4 * (i & 3)) & 15]];
        }
        if (r < 10) {
            for (int c = 0; c < 16; c += 4) {
                const uint8_t e = t[c] ^ t[c + 1] ^ t[c + 2] ^ t[c + 3];
                const uint8_t f = t[c];
                t[c] ^= e ^ xt(t[c] ^ t[c + 1]);
                t[c + 1] ^= e ^ xt(t[c + 1] ^ t[c + 2]);
                t[c + 2] ^= e ^ xt(t[c + 2] ^ t[c + 3]);
                t[c + 3] ^= e ^ xt(t[c + 3] ^ f);
            }
        }
        add_key(t, a->rk + 4 * r);
        memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}

void eu_aes_dec(const eu_aes_t *a, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16], t[16];
    memcpy(s, in, 16);
    add_key(s, a->rk + 40);
    for (int r = 9; r >= 0; r--) {
        for (int i = 0; i < 16; i++) { /* the shift the other way */
            t[(i + 4 * (i & 3)) & 15] = s_inv[s[i]];
        }
        add_key(t, a->rk + 4 * r);
        if (r > 0) {
            for (int c = 0; c < 16; c += 4) {
                /* InvMixColumns is MixColumns after this. */
                const uint8_t u = xt(xt(t[c] ^ t[c + 2]));
                const uint8_t v = xt(xt(t[c + 1] ^ t[c + 3]));
                t[c] ^= u;
                t[c + 1] ^= v;
                t[c + 2] ^= u;
                t[c + 3] ^= v;
                const uint8_t e = t[c] ^ t[c + 1] ^ t[c + 2] ^ t[c + 3];
                const uint8_t f = t[c];
                t[c] ^= e ^ xt(t[c] ^ t[c + 1]);
                t[c + 1] ^= e ^ xt(t[c + 1] ^ t[c + 2]);
                t[c + 2] ^= e ^ xt(t[c + 2] ^ t[c + 3]);
                t[c + 3] ^= e ^ xt(t[c + 3] ^ f);
            }
        }
        memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}

/* ---- CMAC, RFC 4493 ----------------------------------------------------- */

void eu_cmac_init(eu_cmac_t *c, const eu_aes_t *a)
{
    memset(c, 0, sizeof(*c));
    c->a = a;
}

void eu_cmac_update(eu_cmac_t *c, const void *p, size_t n)
{
    const uint8_t *q = p;
    while (n-- > 0) {
        if (c->have == 16) { /* full, and not the last one */
            for (int i = 0; i < 16; i++) {
                c->x[i] ^= c->buf[i];
            }
            eu_aes_enc(c->a, c->x, c->x);
            c->have = 0;
        }
        c->buf[c->have++] = *q++;
    }
}

static void twice(uint8_t b[16])
{
    const uint8_t top = b[0] >> 7;
    for (int i = 0; i < 15; i++) {
        b[i] = (uint8_t)(b[i] << 1 | b[i + 1] >> 7);
    }
    b[15] = (uint8_t)((b[15] << 1) ^ (top * 0x87u));
}

void eu_cmac_final(eu_cmac_t *c, uint8_t mac[16])
{
    uint8_t k[16] = {0};
    eu_aes_enc(c->a, k, k);
    twice(k);
    if (c->have < 16) {
        twice(k);
        c->buf[c->have++] = 0x80;
        while (c->have < 16) {
            c->buf[c->have++] = 0;
        }
    }
    for (int i = 0; i < 16; i++) {
        c->x[i] ^= c->buf[i] ^ k[i];
    }
    eu_aes_enc(c->a, c->x, mac);
    eu_wipe(k, sizeof(k));
}

/* ---- key derivation ----------------------------------------------------- */

void eu_x963_kdf(const uint8_t *z, size_t zn, const uint8_t *info, size_t in,
                 uint8_t *out, size_t on)
{
    uint8_t h[32];
    for (uint32_t c = 1; on > 0; c++) {
        const uint8_t be[4] = {(uint8_t)(c >> 24), (uint8_t)(c >> 16),
                               (uint8_t)(c >> 8), (uint8_t)c};
        ag_sha256_t   s;
        eu_sha_init(&s);
        eu_sha_update(&s, z, zn);
        eu_sha_update(&s, be, 4);
        eu_sha_update(&s, info, in);
        eu_sha_final(&s, h);
        const size_t k = on < 32 ? on : 32;
        memcpy(out, h, k);
        out += k;
        on -= k;
        eu_wipe(&s, sizeof(s));
    }
    eu_wipe(h, sizeof(h));
}

/* ---- P-256 -------------------------------------------------------------- */

bool eu_ec_verify(const uint8_t pub[64], const uint8_t hash[32],
                  const uint8_t sig[64])
{
    return p256_ecdsa_verify(sig, pub, hash, 32) == P256_SUCCESS;
}

bool eu_ec_sign(const uint8_t priv[32], const uint8_t hash[32],
                uint8_t sig[64])
{
    return p256_ecdsa_sign(sig, priv, hash, 32) == P256_SUCCESS;
}

bool eu_ec_keypair(uint8_t priv[32], uint8_t pub[64])
{
    return p256_gen_keypair(priv, pub) == P256_SUCCESS;
}

bool eu_ec_ecdh(const uint8_t priv[32], const uint8_t pub[64],
                uint8_t secret[32])
{
    return p256_ecdh_shared_secret(secret, priv, pub) == P256_SUCCESS;
}

/* ---- the secure channel ------------------------------------------------- */

void eu_bsp_keys(eu_bsp_t *b, const uint8_t enc[16], const uint8_t mac[16],
                 const uint8_t chain[16])
{
    eu_aes_key(&b->enc, enc);
    eu_aes_key(&b->mac, mac);
    memcpy(b->chain, chain, 16);
    b->block = 1;
}

bool eu_bsp_open(eu_bsp_t *b, uint8_t *seg, size_t head, size_t len,
                 bool crypted, uint8_t **data, uint32_t *n)
{
    uint8_t   mac[16], iv[16] = {0};
    eu_cmac_t c;

    if (len < head + 8) {
        return false;
    }
    const size_t end = len - 8;
    eu_cmac_init(&c, &b->mac);
    eu_cmac_update(&c, b->chain, 16);
    eu_cmac_update(&c, seg, end);
    eu_cmac_final(&c, mac);
    if (!eu_same(mac, seg + end, 8)) {
        return false;
    }
    memcpy(b->chain, mac, 16);

    /* The counter goes up for a segment that is only signed as well. */
    const uint32_t k = b->block++;
    uint8_t       *p = seg + head;
    size_t         m = end - head;
    if (crypted) {
        if (m == 0 || m % 16 != 0) {
            return false;
        }
        iv[12] = (uint8_t)(k >> 24);
        iv[13] = (uint8_t)(k >> 16);
        iv[14] = (uint8_t)(k >> 8);
        iv[15] = (uint8_t)k;
        eu_aes_enc(&b->enc, iv, iv);
        for (size_t i = 0; i < m; i += 16) {
            uint8_t next[16];
            memcpy(next, p + i, 16);
            eu_aes_dec(&b->enc, p + i, p + i);
            for (int j = 0; j < 16; j++) {
                p[i + j] ^= iv[j];
            }
            memcpy(iv, next, 16);
        }
        const size_t whole = m;
        while (m > 0 && p[m - 1] == 0) {
            m--;
        }
        if (m == 0 || p[m - 1] != 0x80 || whole - m > 15) {
            return false;
        }
        m--;
    }
    *data = p;
    *n = (uint32_t)m;
    return true;
}
