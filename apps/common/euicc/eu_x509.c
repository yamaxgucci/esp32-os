/*
 * eUICC - X.509.  See eu_x509.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "eu_x509.h"

#include <string.h>

#include "eu_crypto.h"
#include "eu_tlv.h"

/* ecdsa-with-SHA256; id-ecPublicKey and prime256v1 */
static const uint8_t ALG_SIG[] = {0x30, 0x0A, 0x06, 0x08, 0x2A, 0x86,
                                  0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02};
static const uint8_t ALG_KEY[] = {0x30, 0x13, 0x06, 0x07, 0x2A, 0x86, 0x48,
                                  0xCE, 0x3D, 0x02, 0x01, 0x06, 0x08, 0x2A,
                                  0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07};
static const uint8_t ROLE[] = {0x67, 0x81, 0x12, 0x01, 0x02, 0x01};

static bool is(const eu_tlv_t *t, const uint8_t *der, size_t n)
{
    return t->all_len == n && memcmp(t->all, der, n) == 0;
}

/* A DER INTEGER as 32 bytes, big end first. */
static bool int32b(const eu_tlv_t *t, uint8_t out[32])
{
    const uint8_t *p = t->v;
    uint32_t       n = t->len;
    if (t->tag != 0x02 || n == 0 || (p[0] & 0x80) != 0) {
        return false;
    }
    while (n > 0 && *p == 0) {
        p++;
        n--;
    }
    if (n > 32) {
        return false;
    }
    memset(out, 0, 32);
    memcpy(out + 32 - n, p, n);
    return true;
}

static bool extension(eu_cert_t *c, const eu_tlv_t *e)
{
    const uint8_t *p = e->v, *end = e->v + e->len;
    eu_tlv_t       id, x, t;
    bool           critical = false;

    if (eu_tlv_next(&p, end, &id) != 1 || id.tag != 0x06 ||
        eu_tlv_next(&p, end, &x) != 1) {
        return false;
    }
    if (x.tag == 0x01) {
        critical = x.len == 1 && x.v[0] != 0;
        if (eu_tlv_next(&p, end, &x) != 1) {
            return false;
        }
    }
    if (x.tag != 0x04 || p != end) {
        return false;
    }
    if (id.len != 3 || id.v[0] != 0x55 || id.v[1] != 0x1D) {
        return !critical;
    }
    switch (id.v[2]) {
    case 0x0E: /* subjectKeyIdentifier */
        if (!eu_tlv_only(x.v, x.len, 0x04, &t) || t.len != 20) {
            return false;
        }
        c->ski = t.v;
        return true;
    case 0x23: /* authorityKeyIdentifier */
        if (!eu_tlv_only(x.v, x.len, 0x30, &t)) {
            return false;
        }
        if (eu_tlv_find(t.v, t.len, 0x80, &t)) {
            if (t.len != 20) {
                return false;
            }
            c->aki = t.v;
        }
        return true;
    case 0x0F: /* keyUsage */
        if (!eu_tlv_only(x.v, x.len, 0x03, &t) || t.len < 2) {
            return false;
        }
        c->usage = t.v[1];
        return true;
    case 0x13: /* basicConstraints */
        if (!eu_tlv_only(x.v, x.len, 0x30, &t)) {
            return false;
        }
        c->ca = t.len >= 3 && t.v[0] == 0x01 && t.v[1] == 0x01 && t.v[2] != 0;
        return true;
    case 0x11: /* subjectAltName */
        if (!eu_tlv_only(x.v, x.len, 0x30, &t)) {
            return false;
        }
        if (eu_tlv_find(t.v, t.len, 0x88, &t)) {
            c->oid = t.v;
            c->oid_len = t.len;
        }
        return true;
    case 0x20: { /* certificatePolicies */
        eu_tlv_t       pol, oid;
        const uint8_t *q;
        if (!eu_tlv_only(x.v, x.len, 0x30, &t)) {
            return false;
        }
        for (q = t.v; eu_tlv_next(&q, t.v + t.len, &pol) == 1;) {
            if (pol.tag != 0x30 ||
                !eu_tlv_find(pol.v, pol.len, 0x06, &oid)) {
                return false;
            }
            if (oid.len == sizeof(ROLE) + 1 &&
                memcmp(oid.v, ROLE, sizeof(ROLE)) == 0 && oid.v[6] < 32) {
                c->roles |= 1u << oid.v[6];
            }
        }
        return true;
    }
    case 0x1E: /* nameConstraints: which EIDs an EUM may issue is for
                * the server to check, and the LPA */
    case 0x1F: /* cRLDistributionPoints */
        return true;
    default:
        return !critical;
    }
}

bool eu_cert_parse(eu_cert_t *c, const uint8_t *der, size_t n)
{
    eu_tlv_t       cert, t, u, s;
    const uint8_t *p, *end, *q;

    memset(c, 0, sizeof(*c));
    if (!eu_tlv_only(der, n, 0x30, &cert)) {
        return false;
    }
    p = cert.v;
    end = cert.v + cert.len;

    eu_tlv_t tbs;
    if (eu_tlv_next(&p, end, &tbs) != 1 || tbs.tag != 0x30 ||
        eu_tlv_next(&p, end, &t) != 1 || !is(&t, ALG_SIG, sizeof(ALG_SIG)) ||
        eu_tlv_next(&p, end, &t) != 1 || t.tag != 0x03 || t.len < 2 ||
        t.v[0] != 0 || p != end) {
        return false;
    }
    c->tbs = tbs.all;
    c->tbs_len = tbs.all_len;
    if (!eu_tlv_only(t.v + 1, t.len - 1, 0x30, &s)) {
        return false;
    }
    q = s.v;
    if (eu_tlv_next(&q, s.v + s.len, &u) != 1 || !int32b(&u, c->sig) ||
        eu_tlv_next(&q, s.v + s.len, &u) != 1 || !int32b(&u, c->sig + 32) ||
        q != s.v + s.len) {
        return false;
    }

    /* version 3, serial, algorithm, issuer, validity, subject, key */
    p = tbs.v;
    end = tbs.v + tbs.len;
    if (eu_tlv_next(&p, end, &t) != 1 || t.tag != 0xA0 || t.len != 3 ||
        t.v[2] != 2 || eu_tlv_next(&p, end, &t) != 1 || t.tag != 0x02 ||
        eu_tlv_next(&p, end, &t) != 1 || !is(&t, ALG_SIG, sizeof(ALG_SIG))) {
        return false;
    }
    if (eu_tlv_next(&p, end, &t) != 1 || t.tag != 0x30) {
        return false;
    }
    c->issuer = t.all;
    c->issuer_len = t.all_len;
    if (eu_tlv_next(&p, end, &t) != 1 || t.tag != 0x30 ||
        eu_tlv_next(&p, end, &t) != 1 || t.tag != 0x30) {
        return false;
    }
    c->subject = t.all;
    c->subject_len = t.all_len;
    for (q = t.v; eu_tlv_next(&q, t.v + t.len, &u) == 1;) {
        /* SET { SEQUENCE { 2.5.4.5, string } } */
        eu_tlv_t       id, v;
        const uint8_t *r;
        if (u.tag != 0x31 || !eu_tlv_find(u.v, u.len, 0x30, &s)) {
            return false;
        }
        r = s.v;
        if (eu_tlv_next(&r, s.v + s.len, &id) == 1 && id.len == 3 &&
            memcmp(id.v, "\x55\x04\x05", 3) == 0 &&
            eu_tlv_next(&r, s.v + s.len, &v) == 1) {
            c->serial = v.v;
            c->serial_len = v.len;
        }
    }
    if (eu_tlv_next(&p, end, &t) != 1 || t.tag != 0x30) {
        return false;
    }
    q = t.v;
    if (eu_tlv_next(&q, t.v + t.len, &u) != 1 ||
        !is(&u, ALG_KEY, sizeof(ALG_KEY)) ||
        eu_tlv_next(&q, t.v + t.len, &u) != 1 || u.tag != 0x03 ||
        u.len != 66 || u.v[0] != 0 || u.v[1] != 4) {
        return false;
    }
    memcpy(c->pub, u.v + 2, 64);

    if (eu_tlv_next(&p, end, &t) != 1 || t.tag != 0xA3 || p != end ||
        !eu_tlv_only(t.v, t.len, 0x30, &t)) {
        return false;
    }
    for (q = t.v; q < t.v + t.len;) {
        if (eu_tlv_next(&q, t.v + t.len, &u) != 1 || u.tag != 0x30 ||
            !extension(c, &u)) {
            return false;
        }
    }
    return true;
}

bool eu_cert_signed_by(const eu_cert_t *c, const uint8_t pub[64],
                       const uint8_t ski[20])
{
    ag_sha256_t s;
    uint8_t     h[32];
    if (c->aki == NULL || memcmp(c->aki, ski, 20) != 0) {
        return false;
    }
    eu_sha_init(&s);
    eu_sha_update(&s, c->tbs, c->tbs_len);
    eu_sha_final(&s, h);
    return eu_ec_verify(pub, h, c->sig);
}
