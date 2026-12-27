/*
 * eUICC - as much of X.509 as an RSP certificate needs (SGP.22 4.5): ECDSA with
 * SHA-256 on P-256, and the extensions by which the eUICC tells one role from
 * another.  A certificate with a critical extension this does not know is
 * refused.
 *
 * There is no clock in an eUICC, so the dates are not looked at; SGP.22 leaves
 * them to the LPA.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef EU_X509_H
#define EU_X509_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The last number of 2.23.146.1.2.1.x, the roles of SGP.22. */
enum {
    EU_ROLE_CI = 0,
    EU_ROLE_EUICC = 1,
    EU_ROLE_EUM = 2,
    EU_ROLE_DP_AUTH = 4,
    EU_ROLE_DP_PB = 5,
    EU_ROLE_DS_AUTH = 7,
};

#define EU_KU_SIGN 0x80u     /* digitalSignature */
#define EU_KU_CERTSIGN 0x04u /* keyCertSign */

/* Points into the certificate it was read from. */
typedef struct {
    const uint8_t *tbs;
    uint32_t       tbs_len;
    const uint8_t *issuer, *subject;
    uint32_t       issuer_len, subject_len;
    const uint8_t *aki, *ski; /* 20 bytes each, or NULL */
    const uint8_t *oid;       /* the registered id of subjectAltName */
    uint32_t       oid_len;
    const uint8_t *serial;    /* the subject's serialNumber: an EID */
    uint32_t       serial_len;
    uint32_t       roles;     /* bit x for role x */
    uint8_t        usage;
    bool           ca;
    uint8_t        pub[64], sig[64];
} eu_cert_t;

/* `der` is one certificate and nothing after it. */
bool eu_cert_parse(eu_cert_t *c, const uint8_t *der, size_t n);

/* Signed by this key, whose certificate has this subject key identifier. */
bool eu_cert_signed_by(const eu_cert_t *c, const uint8_t pub[64],
                       const uint8_t ski[20]);

static inline bool eu_cert_is(const eu_cert_t *c, int role)
{
    return (c->roles & (1u << role)) != 0;
}

#endif /* EU_X509_H */
