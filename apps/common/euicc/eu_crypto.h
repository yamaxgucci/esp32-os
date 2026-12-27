/*
 * eUICC - the arithmetic of SGP.22: SHA-256, AES-128 (CBC and CMAC), the X9.63
 * key derivation, and ECDSA/ECDH on P-256 (third_party/p256-m).
 *
 * SHA-256 is the kernel's: a program calls it through the ABI, the host tests
 * link the same file.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef EU_CRYPTO_H
#define EU_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef AG_HOST
#include <argon/crypto.h>
#define eu_sha_init   ag_crypto_sha256_init
#define eu_sha_update ag_crypto_sha256_update
#define eu_sha_final  ag_crypto_sha256_final
#else
#include <argon/argon.h>
#define eu_sha_init   ag_sha256_init
#define eu_sha_update ag_sha256_update
#define eu_sha_final  ag_sha256_final
#endif

/* Where random bytes come from.  Without it nothing can be signed. */
void eu_random_source(bool (*fill)(void *buf, size_t len));
bool eu_random(void *buf, size_t len);

void eu_wipe(void *p, size_t n);
bool eu_same(const void *a, const void *b, size_t n); /* in constant time */

typedef struct {
    uint32_t rk[44];
} eu_aes_t;

void eu_aes_key(eu_aes_t *a, const uint8_t key[16]);
void eu_aes_enc(const eu_aes_t *a, const uint8_t in[16], uint8_t out[16]);
void eu_aes_dec(const eu_aes_t *a, const uint8_t in[16], uint8_t out[16]);

typedef struct {
    const eu_aes_t *a;
    uint8_t         x[16], buf[16];
    uint32_t        have;
} eu_cmac_t;

void eu_cmac_init(eu_cmac_t *c, const eu_aes_t *a);
void eu_cmac_update(eu_cmac_t *c, const void *p, size_t n);
void eu_cmac_final(eu_cmac_t *c, uint8_t mac[16]);

/* ANSI X9.63 with SHA-256. */
void eu_x963_kdf(const uint8_t *z, size_t zn, const uint8_t *info, size_t in,
                 uint8_t *out, size_t on);

/* Points are X || Y, 64 bytes, signatures R || S. */
bool eu_ec_verify(const uint8_t pub[64], const uint8_t hash[32],
                  const uint8_t sig[64]);
bool eu_ec_sign(const uint8_t priv[32], const uint8_t hash[32],
                uint8_t sig[64]);
bool eu_ec_keypair(uint8_t priv[32], uint8_t pub[64]);
bool eu_ec_ecdh(const uint8_t priv[32], const uint8_t pub[64],
                uint8_t secret[32]);

/*
 * The secure channel of a bound profile package (SGP.22 2.5, SCP03t): every
 * segment is a TLV whose value is data and eight bytes of MAC, each MAC over
 * the whole MAC before it.
 */
typedef struct {
    eu_aes_t enc, mac;
    uint8_t  chain[16];
    uint32_t block;
} eu_bsp_t;

void eu_bsp_keys(eu_bsp_t *b, const uint8_t enc[16], const uint8_t mac[16],
                 const uint8_t chain[16]);
/*
 * A whole segment, head included.  On success *data (inside `seg`) and *n are
 * what was in it; `crypted` segments are deciphered in place and unpadded.
 * False: the MAC or the padding is wrong, and the channel must be dropped.
 */
bool eu_bsp_open(eu_bsp_t *b, uint8_t *seg, size_t head, size_t len,
                 bool crypted, uint8_t **data, uint32_t *n);

#endif /* EU_CRYPTO_H */
