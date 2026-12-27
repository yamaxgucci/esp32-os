/*
 * ArgonOS - the test eUICC (apps/common/euicc): its TLV and arithmetic against
 * published vectors, then the whole card against a small SM-DP+ that lives
 * here, with keys made on the spot.
 *
 * What the little server proves is that the card does what SGP.22 says as this
 * tree reads it.  That others read it the same way is what tools/esim/e2e.py is
 * for: lpac and osmo-smdpp, neither of them ours.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../apps/common/euicc/eu_card.h"
#include "../apps/common/euicc/eu_wire.h"
#include "../apps/common/euicc/eu_x509.h"

#include "test.h"

static void unhex(const char *s, uint8_t *to)
{
    for (; s[0] != 0; s += 2) {
        unsigned v = 0;
        (void)sscanf(s, "%2x", &v);
        *to++ = (uint8_t)v;
    }
}

static bool is_hex(const uint8_t *b, const char *want)
{
    uint8_t w[256];
    unhex(want, w);
    return memcmp(b, w, strlen(want) / 2) == 0;
}

/* ---- TLV ---------------------------------------------------------------- */

static void test_tlv(void)
{
    uint8_t        b[400];
    uint32_t       tag, len;
    eu_tlv_t       t;
    const uint8_t *p;

    unhex("BF3805800301FF7F", b);
    AG_CHECK_INT(eu_tlv_head(b, 8, &tag, &len), 3);
    AG_CHECK(tag == 0xBF38 && len == 5);
    AG_CHECK(eu_tlv_only(b, 8, 0xBF38, &t) && t.all_len == 8);
    AG_CHECK(!eu_tlv_only(b, 7, 0xBF38, &t)); /* a byte short */
    b[8] = 0;
    AG_CHECK(!eu_tlv_only(b, 9, 0xBF38, &t)); /* one too many */

    /* a head in pieces: not wrong, only not all there */
    AG_CHECK_INT(eu_tlv_head(b, 0, &tag, &len), 0);
    AG_CHECK_INT(eu_tlv_head(b, 1, &tag, &len), 0);
    AG_CHECK_INT(eu_tlv_head(b, 2, &tag, &len), 0);
    unhex("308203E8", b);
    AG_CHECK_INT(eu_tlv_head(b, 3, &tag, &len), 0);
    AG_CHECK_INT(eu_tlv_head(b, 4, &tag, &len), 4);
    AG_CHECK_INT(len, 1000);
    unhex("3080", b); /* indefinite */
    AG_CHECK_INT(eu_tlv_head(b, 2, &tag, &len), -1);
    unhex("3084FFFFFFFF", b); /* longer than anything here */
    AG_CHECK_INT(eu_tlv_head(b, 6, &tag, &len), -1);
    unhex("DF81818101", b); /* a tag of four bytes */
    AG_CHECK_INT(eu_tlv_head(b, 5, &tag, &len), -1);
    unhex("3083FFFFFF00", b); /* a length past the end must not wrap */
    p = b;
    AG_CHECK_INT(eu_tlv_next(&p, b + 6, &t), -1);
    AG_CHECK(p == b);

    /* DER has one way to write a length and an integer */
    static const struct { uint32_t v; const char *hex; } ints[] = {
        {0, "020100"}, {127, "02017F"}, {128, "02020080"},
        {256, "02020100"}, {0x80000000u, "02050080000000"}};
    for (size_t i = 0; i < sizeof(ints) / sizeof(ints[0]); i++) {
        eu_w_t   w;
        uint32_t v = 1;
        eu_w_init(&w, b, sizeof(b));
        eu_w_uint(&w, 2, ints[i].v);
        AG_CHECK_INT(w.n, strlen(ints[i].hex) / 2);
        AG_CHECK(is_hex(b, ints[i].hex));
        AG_CHECK(eu_tlv_only(b, w.n, 2, &t) && eu_tlv_uint(&t, &v) &&
                 v == ints[i].v);
    }
    static const uint32_t sizes[] = {0, 127, 128, 255, 256, 300};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        static uint8_t out[700];
        eu_w_t         w;
        eu_w_init(&w, out, sizeof(out));
        const uint32_t m = eu_w_open(&w);
        eu_w_raw(&w, b, sizes[i]);
        eu_w_close(&w, 0xBF25, m);
        AG_CHECK_INT(w.n, eu_tlv_head_size(0xBF25, sizes[i]) + sizes[i]);
        AG_CHECK(eu_tlv_only(out, w.n, 0xBF25, &t) && t.len == sizes[i] &&
                 memcmp(t.v, b, sizes[i]) == 0);
    }
    eu_w_t w; /* no room: said once, and nothing written past the end */
    memset(b, 0xEE, sizeof(b));
    eu_w_init(&w, b, 4);
    eu_w_tlv(&w, 4, "abc", 3);
    AG_CHECK(w.bad && b[4] == 0xEE);
}

/* ---- arithmetic --------------------------------------------------------- */

static uint32_t s_rnd;

static bool fill(void *buf, size_t n) /* repeatable on purpose */
{
    uint8_t *p = buf;
    while (n-- > 0) {
        s_rnd = s_rnd * 1103515245u + 12345u;
        *p++ = (uint8_t)(s_rnd >> 16);
    }
    return true;
}

static bool no_fill(void *buf, size_t n)
{
    (void)buf;
    (void)n;
    return false;
}

static void test_crypto(void)
{
    uint8_t   key[64], in[128], out[128], sig[64], pub[64], h[32];
    eu_aes_t  a;
    eu_cmac_t c;

    /* FIPS 197, C.1 */
    unhex("000102030405060708090a0b0c0d0e0f", key);
    unhex("00112233445566778899aabbccddeeff", in);
    eu_aes_key(&a, key);
    eu_aes_enc(&a, in, out);
    AG_CHECK(is_hex(out, "69c4e0d86a7b0430d8cdb78070b4c55a"));
    eu_aes_dec(&a, out, out);
    AG_CHECK(memcmp(out, in, 16) == 0);

    /* RFC 4493, 4 */
    static const struct { int n; const char *mac; } macs[] = {
        {0, "bb1d6929e95937287fa37d129b756746"},
        {16, "070a16b46b4d4144f79bdd9dd04a287c"},
        {40, "dfa66747de9ae63030ca32611497c827"},
        {64, "51f0bebf7e3b9d92fc49741779363cfe"}};
    unhex("2b7e151628aed2a6abf7158809cf4f3c", key);
    unhex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
          "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710",
          in);
    eu_aes_key(&a, key);
    for (int i = 0; i < 4; i++) {
        eu_cmac_init(&c, &a);
        eu_cmac_update(&c, in, macs[i].n / 3); /* in two pieces */
        eu_cmac_update(&c, in + macs[i].n / 3, macs[i].n - macs[i].n / 3);
        eu_cmac_final(&c, out);
        AG_CHECK(is_hex(out, macs[i].mac));
    }

    /* NIST CAVS, ansx963_2001 with SHA-256 */
    unhex("96c05619d56c328ab95fe84b18264b08725b85e33fd34f08", in);
    eu_x963_kdf(in, 24, NULL, 0, out, 16);
    AG_CHECK(is_hex(out, "443024c3dae66b95e6f5670601558f71"));
    unhex("22518b10e70f2a3f243810ae3254139efbee04aa57c7af7d", in);
    unhex("75eef81aa3041e33b80971203d2c0c52", key);
    eu_x963_kdf(in, 24, key, 16, out, 128);
    AG_CHECK(is_hex(
        out,
        "c498af77161cc59f2962b9a713e2b215152d139766ce34a776df11866a69bf2e"
        "52a13d9c7c6fc878c50c5ea0bc7b00e0da2447cfd874f6cf92f30d0097111485"
        "500c90c3af8b487872d04685d14c8d1dc8d7fa08beb0ce0ababc11f0bd496269"
        "142d43525a78e5bc79a17f59676a5706dc54d54d4d1f0bd7e386128ec26afc21"));

    /* RFC 6979, A.2.5: P-256, SHA-256, "sample" */
    unhex("60FED4BA255A9D31C961EB74C6356D68C049B8923B61FA6CE669622E60F29FB6"
          "7903FE1008B8BC99A41AE9E95628BC64F2F1B20C2D7E9F5177A3C294D4462299",
          pub);
    unhex("EFD48B2AACB6A8FD1140DD9CD45E81D69D2C877B56AAF991C34D0EA84EAF3716"
          "F7CB1C942D657C41D436C7A1B6E29F65F3E900DBB9AFF4064DC4AB2F843ACDA8",
          sig);
    ag_sha256_t s;
    eu_sha_init(&s);
    eu_sha_update(&s, "sample", 6);
    eu_sha_final(&s, h);
    AG_CHECK(eu_ec_verify(pub, h, sig));
    sig[63] ^= 1;
    AG_CHECK(!eu_ec_verify(pub, h, sig));
    sig[63] ^= 1;
    h[0] ^= 1;
    AG_CHECK(!eu_ec_verify(pub, h, sig));
    h[0] ^= 1;
    pub[0] ^= 1; /* not a point of the curve */
    AG_CHECK(!eu_ec_verify(pub, h, sig));

    /* NIST CAVS, KAS ECC CDH primitive, P-256, the first */
    unhex("700c48f77f56584c5cc632ca65640db91b6bacce3a4df6b42ce7cc838833d287"
          "db71e509e3fd9b060ddb20ba5c51dcc5948d46fbf640dfe0441782cab85fa4ac",
          pub);
    unhex("7d7dc5f71eb29ddaf80d6214632eeae03d9058af1fb6d22ed80badb62bc1a534",
          key);
    AG_CHECK(eu_ec_ecdh(key, pub, out));
    AG_CHECK(is_hex(out, "46fc62106420ff012e54a434fbdd2d25"
                         "ccc5852060561e68040dd7778997bd7b"));

    /* and our own signature, made with a key made here */
    eu_random_source(fill);
    AG_CHECK(eu_ec_keypair(key, pub) && eu_ec_sign(key, h, sig) &&
             eu_ec_verify(pub, h, sig));
    eu_random_source(no_fill); /* no random numbers: no signature, not a bad one */
    AG_CHECK(!eu_ec_sign(key, h, sig) && !eu_ec_keypair(key, pub));
    eu_random_source(fill);
}

/* ---- a disk in memory --------------------------------------------------- */

typedef struct {
    char     name[12];
    uint8_t  b[20000];
    uint32_t n;
} file_t;

static file_t s_disk[40];
static int    s_writes = -1; /* how many more before the power goes; -1 never */
static long   s_full = -1;   /* how many more bytes before the disk is full */

static file_t *disk(const char *name, bool make)
{
    file_t *hole = NULL;
    for (int i = 0; i < 40; i++) {
        if (strcmp(s_disk[i].name, name) == 0) {
            return &s_disk[i];
        }
        if (hole == NULL && s_disk[i].name[0] == 0) {
            hole = &s_disk[i];
        }
    }
    if (make && hole != NULL) {
        strcpy(hole->name, name);
        hole->n = 0;
        return hole;
    }
    return NULL;
}

static int32_t d_read(void *x, const char *name, uint32_t off, void *b,
                      uint32_t n)
{
    file_t *f = disk(name, false);
    (void)x;
    if (f == NULL) {
        return -1;
    }
    const uint32_t k = off >= f->n ? 0 : f->n - off < n ? f->n - off : n;
    memcpy(b, f->b + off, k);
    return (int32_t)k;
}

static bool d_write(void *x, const char *name, uint32_t off, const void *b,
                    uint32_t n)
{
    (void)x;
    if (s_writes == 0) {
        return true; /* the power is off; nobody is there to be told */
    }
    if (s_full >= 0 && (long)n > s_full) {
        return false;
    }
    file_t *f = disk(name, true);
    if (off == 0) {
        f->n = 0;
    }
    AG_CHECK(off == f->n && f->n + n <= sizeof(f->b));
    if (s_writes == 1) {
        n /= 2; /* the last one is torn */
    }
    if (s_writes > 0) {
        s_writes--;
    }
    if (s_full >= 0) {
        s_full -= (long)n;
    }
    memcpy(f->b + f->n, b, n);
    f->n += n;
    return true;
}

static int32_t d_size(void *x, const char *name)
{
    const file_t *f = disk(name, false);
    (void)x;
    return f == NULL ? -1 : (int32_t)f->n;
}

static void d_remove(void *x, const char *name)
{
    file_t *f = disk(name, false);
    (void)x;
    if (s_writes == 0) {
        return;
    }
    if (s_writes > 0) {
        s_writes--;
    }
    if (f != NULL) {
        f->name[0] = 0;
    }
}

static uint32_t d_room(void *x)
{
    (void)x;
    return 100000;
}

static const eu_store_t STORE = {NULL, d_read, d_write, d_size, d_remove,
                                 d_room};

static int files(char kind)
{
    int n = 0;
    for (int i = 0; i < 40; i++) {
        n += s_disk[i].name[0] == kind;
    }
    return n;
}

/* ---- certificates ------------------------------------------------------- */

typedef struct {
    uint8_t  priv[32], pub[64], id[20];
    uint8_t  der[700];
    uint32_t n;
} who_t;

static who_t s_ci, s_eum, s_own, s_dpa, s_dpb, s_thief;

static void hash_sign(const uint8_t priv[32], const void *a, uint32_t an,
                      const void *b, uint32_t bn, uint8_t sig[64])
{
    ag_sha256_t s;
    uint8_t     h[32];
    eu_sha_init(&s);
    eu_sha_update(&s, a, an);
    eu_sha_update(&s, b, bn);
    eu_sha_final(&s, h);
    AG_CHECK(eu_ec_sign(priv, h, sig));
}

static bool hash_check(const uint8_t pub[64], const void *a, uint32_t an,
                       const void *b, uint32_t bn, const uint8_t *sig)
{
    ag_sha256_t s;
    uint8_t     h[32];
    eu_sha_init(&s);
    eu_sha_update(&s, a, an);
    eu_sha_update(&s, b, bn);
    eu_sha_final(&s, h);
    return eu_ec_verify(pub, h, sig);
}

static void w_name(eu_w_t *w, const char *cn, const char *serial)
{
    const uint32_t m = eu_w_open(w);
    for (int i = 0; i < 2; i++) {
        const char *s = i ? serial : cn;
        if (s != NULL) {
            const uint32_t a = eu_w_open(w);
            eu_w_tlv(w, 0x06, i ? "\x55\x04\x05" : "\x55\x04\x03", 3);
            eu_w_tlv(w, i ? 0x13 : 0x0C, s, (uint32_t)strlen(s));
            eu_w_close(w, 0x30, a);
            eu_w_close(w, 0x31, a);
        }
    }
    eu_w_close(w, 0x30, m);
}

static void w_ext(eu_w_t *w, uint8_t id, bool critical, const char *hex,
                  const uint8_t *tail, uint32_t tail_n)
{
    uint8_t        b[64], oid[3] = {0x55, 0x1D, id};
    const uint32_t m = eu_w_open(w), n = (uint32_t)strlen(hex) / 2;
    unhex(hex, b);
    eu_w_tlv(w, 0x06, oid, 3);
    if (critical) {
        eu_w_tlv(w, 0x01, "\xFF", 1);
    }
    eu_w_head(w, 0x04, n + tail_n);
    eu_w_raw(w, b, n);
    eu_w_raw(w, tail, tail_n);
    eu_w_close(w, 0x30, m);
}

static void w_sig_der(eu_w_t *w, const uint8_t sig[64])
{
    const uint32_t m = eu_w_open(w);
    eu_w_raw(w, "", 1);
    const uint32_t s = eu_w_open(w);
    for (int i = 0; i < 64; i += 32) {
        uint8_t  v[33] = {0};
        uint32_t k = 0;
        memcpy(v + 1, sig + i, 32);
        while (k < 32 && v[k] == 0 && (v[k + 1] & 0x80) == 0) {
            k++;
        }
        eu_w_tlv(w, 0x02, v + k, 33 - k);
    }
    eu_w_close(w, 0x30, s);
    eu_w_close(w, 0x03, m);
}

/* A certificate for `x`, whose keys are made here; `by` signs, `as` is whose
 * identifier it carries.  odd: an unknown critical extension. */
static void certify(who_t *x, const who_t *by, const who_t *as, int role,
                    const char *serial, uint8_t server, bool odd)
{
    static const char ALG[] = "300A06082A8648CE3D040302";
    static const char KEY[] = "301306072A8648CE3D020106082A8648CE3D030107";
    uint8_t     b[32], sig[64];
    ag_sha256_t s;
    eu_w_t      w;

    AG_CHECK(eu_ec_keypair(x->priv, x->pub));
    eu_sha_init(&s);
    eu_sha_update(&s, x->pub, 64);
    eu_sha_final(&s, b);
    memcpy(x->id, b, 20);

    eu_w_init(&w, x->der, sizeof(x->der));
    eu_w_raw(&w, "\xA0\x03\x02\x01\x02", 5);
    eu_w_uint(&w, 0x02, 77);
    unhex(ALG, b);
    eu_w_raw(&w, b, 12);
    w_name(&w, "issuer", NULL);
    uint32_t m = eu_w_open(&w);
    eu_w_tlv(&w, 0x17, "200401000000Z", 13);
    eu_w_tlv(&w, 0x17, "490401000000Z", 13);
    eu_w_close(&w, 0x30, m);
    w_name(&w, "subject", serial);
    m = eu_w_open(&w);
    unhex(KEY, b);
    eu_w_raw(&w, b, 21);
    eu_w_head(&w, 0x03, 66);
    eu_w_raw(&w, "\x00\x04", 2);
    eu_w_raw(&w, x->pub, 64);
    eu_w_close(&w, 0x30, m);

    const uint8_t r = (uint8_t)role;
    m = eu_w_open(&w);
    if (as != NULL) {
        w_ext(&w, 0x23, false, "30168014", as->id, 20);
    }
    w_ext(&w, 0x0E, false, "0414", x->id, 20);
    w_ext(&w, 0x20, true, "300B300906076781120102" "01", &r, 1);
    if (role == EU_ROLE_CI || role == EU_ROLE_EUM) {
        w_ext(&w, 0x13, true, "30030101FF", NULL, 0);
        w_ext(&w, 0x0F, true, "03020204", NULL, 0);
    } else {
        w_ext(&w, 0x0F, true, "03020780", NULL, 0);
    }
    if (server != 0) {
        w_ext(&w, 0x11, false, "300588038837", &server, 1);
    }
    if (odd) {
        w_ext(&w, 0x24, true, "3000", NULL, 0);
    }
    eu_w_close(&w, 0x30, m);
    eu_w_close(&w, 0xA3, m);
    eu_w_close(&w, 0x30, 0);

    hash_sign(by == NULL ? x->priv : by->priv, x->der, w.n, "", 0, sig);
    unhex(ALG, b);
    eu_w_raw(&w, b, 12);
    w_sig_der(&w, sig);
    eu_w_close(&w, 0x30, 0);
    AG_CHECK(!w.bad);
    x->n = w.n;
}

static void identity(const who_t *ci, const uint8_t priv[32])
{
    static uint8_t b[2048];
    eu_w_t         w;
    eu_w_init(&w, b, sizeof(b));
    eu_w_tlv(&w, 0xC0, ci->der, ci->n);
    eu_w_tlv(&w, 0xC1, s_eum.der, s_eum.n);
    eu_w_tlv(&w, 0xC2, s_own.der, s_own.n);
    eu_w_tlv(&w, 0xC3, priv, 32);
    eu_w_close(&w, 0xE0, 0);
    AG_CHECK(!w.bad);
    d_write(NULL, "IDENT.DAT", 0, b, w.n);
}

#define EID "89049032000000000000000000000012"

static void test_x509(void)
{
    eu_cert_t      c;
    static uint8_t b[700];

    certify(&s_ci, NULL, NULL, EU_ROLE_CI, NULL, 0, false);
    certify(&s_eum, &s_ci, &s_ci, EU_ROLE_EUM, NULL, 0, false);
    certify(&s_own, &s_eum, &s_eum, EU_ROLE_EUICC, EID, 0, false);

    AG_CHECK(eu_cert_parse(&c, s_eum.der, s_eum.n));
    AG_CHECK(c.ca && eu_cert_is(&c, EU_ROLE_EUM) &&
             !eu_cert_is(&c, EU_ROLE_DP_AUTH));
    AG_CHECK(memcmp(c.pub, s_eum.pub, 64) == 0);
    AG_CHECK(eu_cert_signed_by(&c, s_ci.pub, s_ci.id));
    AG_CHECK(!eu_cert_signed_by(&c, s_eum.pub, s_ci.id));
    AG_CHECK(!eu_cert_signed_by(&c, s_ci.pub, s_eum.id));
    AG_CHECK(eu_cert_parse(&c, s_own.der, s_own.n) && c.serial_len == 32 &&
             memcmp(c.serial, EID, 32) == 0);

    /* Cut anywhere it is refused; with any one byte changed it is refused or
     * no longer signed.  Either way nothing is read past the end. */
    int cut = 0, forged = 0;
    for (uint32_t i = 0; i < s_own.n; i++) {
        cut += eu_cert_parse(&c, s_own.der, i);
    }
    for (uint32_t i = 0; i < s_own.n; i += 3) {
        memcpy(b, s_own.der, s_own.n);
        b[i] ^= 0x41;
        forged += eu_cert_parse(&c, b, s_own.n) &&
                  eu_cert_signed_by(&c, s_eum.pub, s_eum.id);
    }
    AG_CHECK_INT(cut, 0);
    AG_CHECK_INT(forged, 0);

    certify(&s_thief, &s_ci, &s_ci, EU_ROLE_DP_AUTH, NULL, 1, true);
    AG_CHECK(!eu_cert_parse(&c, s_thief.der, s_thief.n));
}

/* ---- the terminal ------------------------------------------------------- */

static eu_card_t s_card;
static uint8_t   s_ans[30000];
static uint32_t  s_ans_n;

static uint32_t apdu(const char *hex, uint8_t *out)
{
    uint8_t b[300];
    unhex(hex, b);
    return eu_card_apdu(&s_card, b, (uint32_t)strlen(hex) / 2, out);
}

static uint32_t sw_of(const uint8_t *r, uint32_t n)
{
    return (uint32_t)r[n - 2] << 8 | r[n - 1];
}

/* A whole ES10 command, in blocks, and the whole answer in s_ans. */
static uint32_t es10(const uint8_t *cmd, uint32_t n)
{
    uint8_t  b[261], r[EU_REPLY_MAX];
    uint32_t k = 0, code = 0;
    s_ans_n = 0;
    for (uint32_t at = 0, block = 0; at < n; at += k, block++) {
        k = n - at < 200 ? n - at : 200;
        b[0] = 0x81;
        b[1] = 0xE2;
        b[2] = at + k == n ? 0x91 : 0x11;
        b[3] = (uint8_t)block;
        b[4] = (uint8_t)k;
        memcpy(b + 5, cmd + at, k);
        const uint32_t got = eu_card_apdu(&s_card, b, 5 + k, r);
        code = sw_of(r, got);
        if (at + k < n && code != 0x9000) {
            return code;
        }
    }
    while (code >> 8 == 0x61) {
        const uint8_t  more[5] = {0x81, 0xC0, 0, 0, (uint8_t)code};
        const uint32_t got = eu_card_apdu(&s_card, more, 5, r);
        AG_CHECK(s_ans_n + got <= sizeof(s_ans));
        memcpy(s_ans + s_ans_n, r, got - 2);
        s_ans_n += got - 2;
        code = sw_of(r, got);
    }
    return code;
}

static uint32_t es10_hex(const char *hex)
{
    uint8_t b[300];
    unhex(hex, b);
    return es10(b, (uint32_t)strlen(hex) / 2);
}

static bool answer_is(const char *hex)
{
    return s_ans_n == strlen(hex) / 2 && is_hex(s_ans, hex);
}

static int power_on(void)
{
    uint8_t   r[EU_REPLY_MAX];
    const int e = eu_card_init(&s_card, &STORE, s_ci.id);
    if (e == EU_OK) {
        AG_CHECK_INT(apdu("0070000001", r), 3);
        AG_CHECK_INT(r[0], 1);
        const uint32_t n =
            apdu("01A4040010A0000005591010FFFFFFFF8900000100", r);
        AG_CHECK_INT(sw_of(r, n) >> 8, 0x61);
    }
    return e;
}

/* ---- the server --------------------------------------------------------- */

enum {
    BAD_NONE,
    BAD_ROOT,        /* the server's certificate is signed by somebody else */
    BAD_ROLE,        /* a good certificate for another job */
    BAD_SIGNATURE,
    BAD_CHALLENGE,   /* an answer to an earlier question */
    BAD_CI,          /* a root the card has not got */
    BAD_PB_ROOT,
    BAD_PB_SERVER,   /* another server's certificate, and a good one */
    BAD_PB_SIGNATURE,
    BAD_PB_TID,
    BAD_BPP_SIGNATURE,
    BAD_BPP_HOST,
    BAD_MAC,
    BAD_ICCID,       /* the package is of another number than the metadata */
    BAD_END,         /* the package has no end */
    BAD_AFTER_END,
    BAD_RULE,        /* asks for a policy rule nobody allowed */
    BAD_LOST,        /* the terminal stops in the middle */
    BAD_COUNT
};

static uint8_t  s_upp[5000];
static uint32_t s_upp_n;
static uint8_t  s_sent[16];

typedef struct {
    eu_aes_t enc, mac;
    uint8_t  chain[16];
    uint32_t block;
} srv_t;

static void srv_keys(srv_t *v, const uint8_t *k)
{
    eu_aes_key(&v->enc, k + 16);
    eu_aes_key(&v->mac, k + 32);
    memcpy(v->chain, k, 16);
    v->block = 1;
}

static void srv_segment(srv_t *v, eu_w_t *w, uint32_t tag, const uint8_t *d,
                        uint32_t n)
{
    static uint8_t p[1100];
    eu_cmac_t      c;
    uint8_t        iv[16] = {0}, mac[16];
    memcpy(p, d, n);
    if (tag != 0x88) {
        p[n++] = 0x80;
        while (n % 16 != 0) {
            p[n++] = 0;
        }
        iv[15] = (uint8_t)v->block;
        iv[14] = (uint8_t)(v->block >> 8);
        eu_aes_enc(&v->enc, iv, iv);
        for (uint32_t i = 0; i < n; i += 16) {
            for (int j = 0; j < 16; j++) {
                p[i + j] ^= iv[j];
            }
            eu_aes_enc(&v->enc, p + i, p + i);
            memcpy(iv, p + i, 16);
        }
    }
    v->block++;
    const uint32_t from = w->n;
    eu_w_head(w, tag, n + 8);
    eu_w_raw(w, p, n);
    eu_cmac_init(&c, &v->mac);
    eu_cmac_update(&c, v->chain, 16);
    eu_cmac_update(&c, w->b + from, w->n - from);
    eu_cmac_final(&c, mac);
    memcpy(v->chain, mac, 16);
    eu_w_raw(w, mac, 8);
}

/* A profile package: a header with this number, something large, the end. */
static void make_upp(uint8_t last, int bad)
{
    eu_w_t w;
    eu_w_init(&w, s_upp, sizeof(s_upp));
    uint8_t iccid[10] = {0x89, 0x00, 0, 0, 0, 0, 0, 0, 0, last};
    iccid[8] = bad == BAD_ICCID;
    eu_w_uint(&w, 0x80, 2);
    eu_w_uint(&w, 0x81, 1);
    eu_w_tlv(&w, 0x82, "test", 4);
    eu_w_tlv(&w, 0x83, iccid, 10);
    eu_w_close(&w, 0xA0, 0);
    const uint32_t m = eu_w_open(&w);
    for (int i = 0; i < 2500; i++) {
        const uint8_t x = (uint8_t)(i * 7 + last);
        eu_w_raw(&w, &x, 1);
    }
    eu_w_close(&w, 0xB0, m);
    if (bad != BAD_END) {
        eu_w_tlv(&w, 0xAA, "\xA0\x00", 2);
    }
    if (bad == BAD_AFTER_END) {
        eu_w_tlv(&w, 0xA1, "x", 1);
    }
    s_upp_n = w.n;
}

/* The answer: BFxx { A1 { 80 .., 02 code } }, or what is in A0. */
static int refused(uint32_t tag, eu_tlv_t *ok)
{
    eu_tlv_t t, x;
    uint32_t v = 0;
    if (!eu_tlv_only(s_ans, s_ans_n, tag, &t)) {
        return -1;
    }
    if (eu_tlv_only(t.v, t.len, 0xA0, ok)) {
        return 0;
    }
    AG_CHECK(eu_tlv_only(t.v, t.len, 0xA1, &x) &&
             eu_tlv_find(x.v, x.len, 0x02, &x) && eu_tlv_uint(&x, &v));
    return (int)v;
}

/* Of a BF37: 0 installed, else command << 8 | reason.  Signed, or -1. */
static int installed(void)
{
    eu_tlv_t       t, d, sig, r, x, y;
    uint32_t       a = 0, b = 0;
    const uint8_t *p;
    if (!eu_tlv_only(s_ans, s_ans_n, 0xBF37, &t)) {
        return -1;
    }
    p = t.v;
    if (eu_tlv_next(&p, t.v + t.len, &d) != 1 || d.tag != 0xBF27 ||
        eu_tlv_next(&p, t.v + t.len, &sig) != 1 || sig.tag != 0x5F37 ||
        !hash_check(s_own.pub, d.all, d.all_len, "", 0, sig.v) ||
        !eu_tlv_find(d.v, d.len, 0xA2, &r)) {
        return -1;
    }
    if (eu_tlv_find(r.v, r.len, 0xA0, &x)) {
        return 0;
    }
    AG_CHECK(eu_tlv_find(r.v, r.len, 0xA1, &x));
    AG_CHECK(eu_tlv_find(x.v, x.len, 0x80, &y) && eu_tlv_uint(&y, &a) &&
             eu_tlv_find(x.v, x.len, 0x81, &y) && eu_tlv_uint(&y, &b));
    return (int)(a << 8 | b);
}

static const char ADDR[] = "smdp.test.example";

/*
 * A download from beginning to end, with one thing wrong.
 * 0 installed; 1xx refused at authentication, 2xx at preparation, 1xxx a
 * failed installation: 1000 + command * 100 + reason; -1 no sense at all.
 */
static int download(uint8_t last, int bad, bool own_keys)
{
    static uint8_t b[4096], bpp[6000];
    uint8_t        tid[8] = {1, 2, 3, 4, 5, 6, 7, last}, sig[64], card_sig[67];
    eu_w_t         w;
    eu_tlv_t       t, ok, s1, x, s2;
    const uint8_t *p;

    /* the challenge */
    AG_CHECK_INT(es10_hex("BF2E00"), 0x9000);
    AG_CHECK(s_ans_n == 21 && is_hex(s_ans, "BF2E128010"));
    if (bad != BAD_CHALLENGE) {
        memcpy(s_sent, s_ans + 5, 16);
    }

    /* AuthenticateServer */
    who_t *dpa = &s_dpa;
    if (bad == BAD_ROOT) {
        certify(&s_thief, &s_eum, &s_ci, EU_ROLE_DP_AUTH, NULL, 1, false);
        dpa = &s_thief;
    } else if (bad == BAD_ROLE) {
        dpa = &s_dpb;
    }
    eu_w_init(&w, b, sizeof(b));
    eu_w_tlv(&w, 0x80, tid, 8);
    eu_w_tlv(&w, 0x81, s_sent, 16);
    eu_w_tlv(&w, 0x83, ADDR, sizeof(ADDR) - 1);
    eu_w_tlv(&w, 0x84, "0123456789abcdef", 16);
    eu_w_close(&w, 0x30, 0);
    hash_sign(dpa->priv, b, w.n, "", 0, sig);
    sig[5] ^= bad == BAD_SIGNATURE;
    eu_w_tlv(&w, 0x5F37, sig, 64);
    eu_w_tlv(&w, 0x04, bad == BAD_CI ? s_eum.id : s_ci.id, 20);
    eu_w_raw(&w, dpa->der, dpa->n);
    eu_w_raw(&w, "\xA0\x0A\x80\x02MI\xA1\x04\x80\x02XY", 12);
    eu_w_close(&w, 0xBF38, 0);
    AG_CHECK(!w.bad);
    AG_CHECK_INT(es10(b, w.n), 0x9000);
    int e = refused(0xBF38, &ok);
    if (e != 0) {
        return e < 0 ? -1 : 100 + e;
    }
    p = ok.v;
    AG_CHECK(eu_tlv_next(&p, ok.v + ok.len, &s1) == 1 && s1.tag == 0x30 &&
             eu_tlv_next(&p, ok.v + ok.len, &t) == 1 && t.tag == 0x5F37);
    AG_CHECK(hash_check(s_own.pub, s1.all, s1.all_len, "", 0, t.v));
    memcpy(card_sig, t.all, 67);
    /* our challenge and our context come back, and the certificates */
    AG_CHECK(eu_tlv_find(s1.v, s1.len, 0x84, &x) &&
             memcmp(x.v, "0123456789abcdef", 16) == 0);
    AG_CHECK(eu_tlv_find(s1.v, s1.len, 0xA0, &x) && x.len == 10);
    AG_CHECK(eu_tlv_next(&p, ok.v + ok.len, &x) == 1 &&
             x.all_len == s_own.n && memcmp(x.all, s_own.der, s_own.n) == 0);
    AG_CHECK(eu_tlv_next(&p, ok.v + ok.len, &x) == 1 &&
             x.all_len == s_eum.n && memcmp(x.all, s_eum.der, s_eum.n) == 0);

    /* PrepareDownload */
    who_t *dpb = &s_dpb;
    if (bad == BAD_PB_ROOT || bad == BAD_PB_SERVER) {
        certify(&s_thief, bad == BAD_PB_ROOT ? &s_eum : &s_ci, &s_ci,
                EU_ROLE_DP_PB, NULL, bad == BAD_PB_ROOT ? 1 : 2, false);
        dpb = &s_thief;
    }
    eu_w_init(&w, b, sizeof(b));
    if (bad == BAD_PB_TID) {
        tid[0] ^= 1;
    }
    eu_w_tlv(&w, 0x80, tid, 8);
    eu_w_tlv(&w, 0x01, "\x00", 1);
    eu_w_close(&w, 0x30, 0);
    hash_sign(dpb->priv, b, w.n, card_sig, 67, sig);
    sig[40] ^= bad == BAD_PB_SIGNATURE;
    uint8_t sig2[67] = {0x5F, 0x37, 0x40};
    memcpy(sig2 + 3, sig, 64);
    eu_w_raw(&w, sig2, 67);
    eu_w_raw(&w, dpb->der, dpb->n);
    eu_w_close(&w, 0xBF21, 0);
    AG_CHECK_INT(es10(b, w.n), 0x9000);
    e = refused(0xBF21, &ok);
    if (e != 0) {
        return e < 0 ? -1 : 200 + e;
    }
    p = ok.v;
    AG_CHECK(eu_tlv_next(&p, ok.v + ok.len, &s2) == 1 &&
             eu_tlv_next(&p, ok.v + ok.len, &t) == 1 && t.tag == 0x5F37 &&
             hash_check(s_own.pub, s2.all, s2.all_len, sig2, 67, t.v));
    AG_CHECK(eu_tlv_find(s2.v, s2.len, 0x5F49, &x) && x.len == 65);
    uint8_t card_pub[65];
    memcpy(card_pub, x.v, 65);

    /* the package */
    uint8_t priv[32], pub[65] = {4}, z[32], k[48], info[24] = {0x88, 16, 4};
    AG_CHECK(eu_ec_keypair(priv, pub + 1) && eu_ec_ecdh(priv, card_pub + 1, z));
    memcpy(info + 3, "host", 4);
    info[7] = 16;
    unhex(EID, info + 8);
    eu_x963_kdf(z, 32, info, 24, k, 48);
    srv_t v;
    srv_keys(&v, k);

    eu_w_init(&w, bpp, sizeof(bpp));
    eu_w_uint(&w, 0x82, 1);
    eu_w_tlv(&w, 0x80, tid, 8);
    uint32_t m = eu_w_open(&w);
    eu_w_tlv(&w, 0x80, "\x88", 1);
    eu_w_tlv(&w, 0x81, "\x10", 1);
    eu_w_tlv(&w, 0x84, bad == BAD_BPP_HOST ? "hosT" : "host", 4);
    eu_w_close(&w, 0xA6, m);
    eu_w_tlv(&w, 0x5F49, pub, 65);
    uint8_t theirs[68] = {0x5F, 0x49, 65};
    memcpy(theirs + 3, card_pub, 65);
    hash_sign(dpb->priv, bpp, w.n, theirs, 68, sig);
    sig[0] ^= bad == BAD_BPP_SIGNATURE;
    eu_w_tlv(&w, 0x5F37, sig, 64);
    eu_w_close(&w, 0xBF23, 0);
    const uint32_t first = w.n;

    m = eu_w_open(&w);
    srv_segment(&v, &w, 0x87, (const uint8_t *)"\xBF\x24\x00", 3);
    eu_w_close(&w, 0xA0, m);

    /* the metadata, large enough for two segments */
    static uint8_t md[1400], pic[1000];
    eu_w_t         q;
    uint8_t        iccid[10] = {0x98, 0, 0, 0, 0, 0, 0, 0, 0,
                                (uint8_t)(last << 4 | last >> 4)};
    char           name[] = "Name 0";
    name[5] = (char)('0' + last % 10);
    eu_w_init(&q, md, sizeof(md));
    eu_w_tlv(&q, 0x5A, iccid, 10);
    eu_w_tlv(&q, 0x91, "Provider", 8);
    eu_w_tlv(&q, 0x92, name, 6);
    eu_w_uint(&q, 0x93, 1);
    eu_w_tlv(&q, 0x94, pic, sizeof(pic));
    uint32_t c = eu_w_open(&q);
    for (int i = 0; i < 2; i++) { /* install and enable to one, the rest and
                                     enable to another */
        const uint32_t one = eu_w_open(&q);
        eu_w_tlv(&q, 0x80, i ? "\x04\x70" : "\x06\xC0", 2);
        eu_w_tlv(&q, 0x81, i ? "two.example" : "one.example", 11);
        eu_w_close(&q, 0x30, one);
    }
    eu_w_close(&q, 0xB6, c);
    if (bad == BAD_RULE) {
        eu_w_tlv(&q, 0x99, "\x05\x20", 2);
    }
    eu_w_close(&q, 0xBF25, 0);
    AG_CHECK(!q.bad);
    m = eu_w_open(&w);
    srv_segment(&v, &w, 0x88, md, 1000);
    srv_segment(&v, &w, 0x88, md + 1000, q.n - 1000);
    eu_w_close(&w, 0xA1, m);

    if (own_keys) {
        uint8_t keys[48], rk[64];
        (void)fill(keys, 48);
        eu_w_init(&q, rk, sizeof(rk));
        eu_w_tlv(&q, 0x80, keys, 16);
        eu_w_tlv(&q, 0x81, keys + 16, 16);
        eu_w_tlv(&q, 0x82, keys + 32, 16);
        eu_w_close(&q, 0xBF26, 0);
        m = eu_w_open(&w);
        srv_segment(&v, &w, 0x87, rk, q.n);
        eu_w_close(&w, 0xA2, m);
        srv_keys(&v, keys);
    }
    make_upp(last, bad);
    m = eu_w_open(&w);
    for (uint32_t at = 0; at < s_upp_n; at += 999) {
        srv_segment(&v, &w, 0x86, s_upp + at,
                    s_upp_n - at < 999 ? s_upp_n - at : 999);
    }
    eu_w_close(&w, 0xA3, m);
    AG_CHECK(!w.bad);
    if (bad == BAD_MAC) {
        bpp[w.n - 100] ^= 1;
    }

    /* BF36's head and BF23, then piece by piece as 2.5.5 has it */
    eu_w_init(&q, b, sizeof(b));
    eu_w_head(&q, 0xBF36, w.n);
    eu_w_raw(&q, bpp, first);
    uint32_t code = es10(b, q.n);
    p = bpp + first;
    while (code == 0x9000 && s_ans_n == 0 && p < bpp + w.n) {
        eu_tlv_t g, s;
        AG_CHECK(eu_tlv_next(&p, bpp + w.n, &g) == 1);
        if (g.tag == 0xA0 || g.tag == 0xA2) {
            code = es10(g.all, g.all_len);
            continue;
        }
        code = es10(g.all, g.all_len - g.len);
        for (const uint8_t *o = g.v;
             code == 0x9000 && s_ans_n == 0 && o < g.v + g.len;) {
            AG_CHECK(eu_tlv_next(&o, g.v + g.len, &s) == 1);
            if (bad == BAD_LOST && g.tag == 0xA3 && o == g.v + g.len) {
                return 1;
            }
            code = es10(s.all, s.all_len);
        }
    }
    AG_CHECK_INT(code, 0x9000);
    e = installed();
    return e <= 0 ? e : 1000 + (e >> 8) * 100 + (e & 255);
}

/* ---- the card ----------------------------------------------------------- */

static int profiles(void)
{
    int n = 0;
    for (int i = 0; i < EU_PROFILES; i++) {
        n += s_card.prof[i].used;
    }
    return n;
}

static int notes(void)
{
    int n = 0;
    for (int i = 0; i < EU_NOTES; i++) {
        n += s_card.note[i].used;
    }
    return n;
}

static void test_identity(void)
{
    who_t other;
    memset(s_disk, 0, sizeof(s_disk));
    AG_CHECK_INT(power_on(), EU_NO_IDENT);
    identity(&s_ci, s_own.priv);
    AG_CHECK_INT(power_on(), EU_OK);
    AG_CHECK(is_hex(s_card.eid, EID));

    identity(&s_ci, s_eum.priv); /* somebody else's key */
    AG_CHECK_INT(power_on(), EU_BAD_IDENT);
    certify(&other, NULL, NULL, EU_ROLE_CI, NULL, 0, false);
    identity(&other, s_own.priv); /* a root this card is not for */
    AG_CHECK_INT(power_on(), EU_NOT_TEST);
    memcpy(other.id, s_ci.id, 20);
    disk("IDENT.DAT", false)->b[900] ^= 1;
    AG_CHECK(power_on() != EU_OK);
    eu_random_source(no_fill);
    AG_CHECK_INT(power_on(), EU_NO_RANDOM);
    eu_random_source(fill);
    identity(&s_ci, s_own.priv);
    AG_CHECK_INT(power_on(), EU_OK);
}

static void test_apdu(void)
{
    uint8_t  r[EU_REPLY_MAX];
    uint32_t n;

#define SW(hex, want)                                                        \
    do {                                                                     \
        n = apdu(hex, r);                                                    \
        AG_CHECK_INT(sw_of(r, n), want);                                     \
    } while (0)

    SW("00A4", 0x6700);
    SW("81E2910003BF2E", 0x6700);               /* shorter than it says */
    SW("00A40004023F00", 0x6A82);               /* no file system */
    SW("80E2910003BF2E00", 0x6985);             /* nobody selected on 0 */
    SW("82E2910003BF2E00", 0x6881);             /* a channel not open */
    SW("C1E2910003BF2E00", 0x6881);
    SW("8112000000", 0x6D00);
    SW("0070000001", 0x9000);
    AG_CHECK_INT(r[0], 2);
    SW("0070000001", 0x9000);
    SW("0070000001", 0x6A81); /* four is all there are */
    SW("00708003", 0x9000);
    SW("00708003", 0x6A86);
    SW("0070800200", 0x9000);

    /* a chain of blocks: the numbers in order, and only then */
    SW("81E2110002BF3E", 0x9000);
    SW("81E2910203015C5A5A5A", 0x6700);
    SW("81E29102035C015A", 0x6A86); /* 1 is missing */
    SW("81E29101035C015A", 0x6A86); /* and the chain is gone */
    SW("81E2110002BF3E", 0x9000);
    SW("81E2910104035C015A", 0x6115);
    SW("81C0000005", 0x6110); /* an answer in pieces */
    SW("81C0000010", 0x9000);
    SW("81C0000000", 0x6985);
    SW("81E2910003BF7F00", 0x6A80); /* no such function */
    SW("81E2910002BF2E", 0x6A80);
    SW("81E29100048601FFFF", 0x6A80); /* a segment of no package */
#undef SW

    AG_CHECK_INT(es10_hex("BF3E035C015A"), 0x9000);
    AG_CHECK(answer_is("BF3E125A10" EID));
    AG_CHECK_INT(es10_hex("BF2D00"), 0x9000);
    AG_CHECK(answer_is("BF2D02A000"));
    AG_CHECK_INT(es10_hex("BF4300"), 0x9000);
    AG_CHECK(answer_is("BF4302A000"));

    /* the server it asks when nothing else is said */
    AG_CHECK_INT(es10_hex("BF3F038001" "61"), 0x9000);
    AG_CHECK(answer_is("BF3F03800100"));
    AG_CHECK_INT(power_on(), EU_OK);
    AG_CHECK_INT(es10_hex("BF3C00"), 0x9000);
    AG_CHECK(is_hex(s_ans, "BF3C1D8001618118"));

    /* a command longer than there is room for */
    static uint8_t big[EU_CMD_MAX + 100];
    AG_CHECK_INT(es10(big, sizeof(big)), 0x6A84);

    /* and noise: anything may be refused, nothing may break */
    for (int i = 0; i < 20000; i++) {
        uint8_t        b[64], len;
        (void)fill(&len, 1);
        (void)fill(b, 64);
        if (i & 1) {
            static const uint8_t head[8] = {0x81, 0xE2, 0x91, 0, 0, 0xBF, 0, 0};
            static const uint8_t f[] = {0x20, 0x21, 0x22, 0x28, 0x29, 0x2B,
                                        0x2D, 0x2E, 0x30, 0x31, 0x32, 0x33,
                                        0x34, 0x36, 0x38, 0x3C, 0x3E, 0x41};
            memcpy(b, head, 8);
            len = (uint8_t)(3 + len % 50);
            b[4] = len;
            b[6] = f[b[63] % sizeof(f)];
            b[7] = (uint8_t)(len - 3);
            n = 5u + len;
        } else {
            n = len % 64u;
        }
        n = eu_card_apdu(&s_card, b, n, r);
        AG_CHECK(n >= 2 && n <= EU_REPLY_MAX);
    }
    memset(s_disk, 0, sizeof(s_disk));
    identity(&s_ci, s_own.priv);
    AG_CHECK_INT(power_on(), EU_OK);
}

static void test_refusals(void)
{
    static const struct { int bad, want; } all[] = {
        {BAD_ROOT, 101},     {BAD_SIGNATURE, 102}, {BAD_ROLE, 105},
        {BAD_CHALLENGE, 106}, {BAD_CI, 107},
        {BAD_PB_ROOT, 201},  {BAD_PB_SERVER, 201}, {BAD_PB_SIGNATURE, 202},
        {BAD_PB_TID, 205},
        {BAD_BPP_SIGNATURE, 1002}, /* initialiseSecureChannel */
        {BAD_BPP_HOST, 1108},      /* other keys: the first MAC is wrong */
        {BAD_MAC, 1508},           /* loadProfileElements, security */
        {BAD_ICCID, 1513}, {BAD_END, 1512}, {BAD_AFTER_END, 1512},
        {BAD_RULE, 1215}, {BAD_LOST, 1},
    };
    (void)fill(s_sent, 16);
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        const int got = download(1, all[i].bad, (i & 1) != 0);
        if (got != all[i].want) {
            printf("  with fault %d:\n", all[i].bad);
        }
        AG_CHECK_INT(got, all[i].want);
        AG_CHECK_INT(profiles(), 0);
        if (all[i].bad == BAD_LOST) {
            AG_CHECK_INT(files('P'), 1); /* half of it is on the disk */
            AG_CHECK_INT(es10_hex("BF2D00"), 0x9000);
        }
        AG_CHECK_INT(files('P'), 0);
    }

    /* a disk that fills up, at any moment */
    for (long room = 0; room < 6000; room += 700) {
        s_full = room;
        const int got = download(1, BAD_NONE, true);
        s_full = -1;
        AG_CHECK(got == 0 || got == 1510 || got == -1);
        AG_CHECK_INT(profiles(), got == 0);
        AG_CHECK_INT(power_on(), EU_OK);
        AG_CHECK_INT(profiles(), got == 0);
        AG_CHECK_INT(files('P'), got == 0 ? 2 : 0);
        if (got == 0) {
            AG_CHECK_INT(eu_card_delete(&s_card, 0), 0);
        }
    }
    memset(s_disk, 0, sizeof(s_disk));
    identity(&s_ci, s_own.priv);
    AG_CHECK_INT(power_on(), EU_OK);
}

/* How many notifications wait, their events in order as letters. */
static const char *waiting(void)
{
    static char to[EU_NOTES + 1];
    eu_tlv_t    t, x;
    int         n = 0;
    AG_CHECK_INT(es10_hex("BF2800"), 0x9000);
    AG_CHECK(eu_tlv_only(s_ans, s_ans_n, 0xBF28, &t) &&
             eu_tlv_only(t.v, t.len, 0xA0, &t));
    for (const uint8_t *p = t.v; eu_tlv_next(&p, t.v + t.len, &x) == 1;) {
        eu_tlv_t e;
        AG_CHECK(x.tag == 0xBF2F && eu_tlv_find(x.v, x.len, 0x81, &e));
        to[n++] = is_hex(e.v, "0780")   ? 'I'
                  : is_hex(e.v, "0640") ? 'E'
                  : is_hex(e.v, "0520") ? 'D'
                  : is_hex(e.v, "0410") ? 'X'
                                        : '?';
    }
    to[n] = 0;
    return to;
}

static void test_life(void)
{
    eu_tlv_t t, x, y;
    char     text[80];

    AG_CHECK_INT(download(1, BAD_NONE, true), 0);
    AG_CHECK_INT(download(2, BAD_NONE, false), 0);
    AG_CHECK_INT(download(1, BAD_NONE, true), 1209); /* it is there already */
    AG_CHECK_INT(profiles(), 2);
    /* what is kept is what was sent */
    make_upp(2, BAD_NONE);
    AG_CHECK(disk("P1.UPP", false)->n == s_upp_n &&
             memcmp(disk("P1.UPP", false)->b, s_upp, s_upp_n) == 0);
    AG_CHECK(eu_card_verify(&s_card, 0) && eu_card_verify(&s_card, 1));
    disk("P1.UPP", false)->b[1000] ^= 1;
    AG_CHECK(!eu_card_verify(&s_card, 1));
    disk("P1.UPP", false)->b[1000] ^= 1;
    eu_card_text(&s_card, 1, 0x92, text, sizeof(text));
    AG_CHECK_STR(text, "Name 2");
    eu_card_text(&s_card, 1, 0x92, text, 4);
    AG_CHECK_STR(text, "Nam");
    eu_iccid_text(s_card.prof[1].iccid, text);
    AG_CHECK_STR(text, "89000000000000000002");
    /* a result each, and one to the address that asked for installations */
    AG_CHECK_STR(waiting(), "IIIII");
    while (notes() > 0) { /* collected */
        for (int i = 0; i < EU_NOTES; i++) {
            if (s_card.note[i].used) {
                char hex[20];
                snprintf(hex, sizeof(hex), "BF30038001%02X",
                         (unsigned)s_card.note[i].seq);
                AG_CHECK_INT(es10_hex(hex), 0x9000);
                AG_CHECK(answer_is("BF3003800100"));
            }
        }
    }
    AG_CHECK_INT(es10_hex("BF300380017F"), 0x9000);
    AG_CHECK(answer_is("BF3003800101")); /* nothing to delete */

    /* the list, with a picture that is in no buffer of the card */
    AG_CHECK_INT(es10_hex("BF2D00"), 0x9000);
    AG_CHECK(eu_tlv_only(s_ans, s_ans_n, 0xBF2D, &t) &&
             eu_tlv_only(t.v, t.len, 0xA0, &t));
    int n = 0;
    for (const uint8_t *p = t.v; eu_tlv_next(&p, t.v + t.len, &x) == 1; n++) {
        AG_CHECK(x.tag == 0xE3 && eu_tlv_find(x.v, x.len, 0x94, &y) &&
                 y.len == 1000);
        AG_CHECK(eu_tlv_find(x.v, x.len, 0x9F70, &y) && y.v[0] == 0);
        AG_CHECK(eu_tlv_find(x.v, x.len, 0x95, &y) && y.v[0] == 2);
        AG_CHECK(!eu_tlv_find(x.v, x.len, 0xB6, &y)); /* not asked for */
    }
    AG_CHECK_INT(n, 2);
    /* one of them, and of it the number and the state */
    AG_CHECK_INT(es10_hex("BF2D13A00C5A0A980000000000000000205C035A9F70"),
                 0x9000);
    AG_CHECK(answer_is("BF2D14A012E3105A0A980000000000000000209F700100"));

    /* on, the other on, off; each told to whom it concerns */
    AG_CHECK_INT(es10_hex("BF3111A00C5A0A980000000000000000108101FF"), 0x9000);
    AG_CHECK(answer_is("BF3103800100"));
    AG_CHECK_INT(eu_card_enabled(&s_card), 0);
    AG_CHECK_STR(waiting(), "EE");
    AG_CHECK_INT(es10_hex("BF3111A00C5A0A980000000000000000108101FF"), 0x9000);
    AG_CHECK(answer_is("BF3103800102")); /* it is on already */
    AG_CHECK_INT(
        es10_hex("BF3117A0124F10A0000005591010FFFFFFFF8900001100810100"),
        0x9000); /* the other, by its AID */
    AG_CHECK(answer_is("BF3103800100"));
    AG_CHECK_INT(eu_card_enabled(&s_card), 1);
    AG_CHECK_STR(waiting(), "EEDEE");
    AG_CHECK_INT(es10_hex("BF330C5A0A98000000000000000020"), 0x9000);
    AG_CHECK(answer_is("BF3303800102")); /* not while it is on */
    AG_CHECK_INT(es10_hex("BF330C5A0A98000000000000000090"), 0x9000);
    AG_CHECK(answer_is("BF3303800101"));

    /* a name of one's own */
    AG_CHECK_INT(es10_hex("BF29115A0A980000000000000000209003" "4D6F65"),
                 0x9000);
    AG_CHECK(answer_is("BF2903800100"));

    /* a notification as a server gets it: signed, with both certificates */
    AG_CHECK_INT(es10_hex("BF2B00"), 0x9000);
    AG_CHECK(eu_tlv_only(s_ans, s_ans_n, 0xBF2B, &t) &&
             eu_tlv_only(t.v, t.len, 0xA0, &t));
    n = 0;
    for (const uint8_t *p = t.v; eu_tlv_next(&p, t.v + t.len, &x) == 1; n++) {
        const uint8_t *q = x.v, *end = x.v + x.len;
        eu_tlv_t       md, sig, own, eum;
        AG_CHECK(x.tag == 0x30 && eu_tlv_next(&q, end, &md) == 1 &&
                 eu_tlv_next(&q, end, &sig) == 1 &&
                 eu_tlv_next(&q, end, &own) == 1 &&
                 eu_tlv_next(&q, end, &eum) == 1 && q == end);
        AG_CHECK(hash_check(s_own.pub, md.all, md.all_len, "", 0, sig.v));
        AG_CHECK(own.all_len == s_own.n &&
                 memcmp(own.all, s_own.der, s_own.n) == 0);
        AG_CHECK(eum.all_len == s_eum.n &&
                 memcmp(eum.all, s_eum.der, s_eum.n) == 0);
    }
    AG_CHECK_INT(n, 5);
    AG_CHECK_INT(es10_hex("BF2B05A00380017F"), 0x9000);
    AG_CHECK(answer_is("BF2B03810101")); /* no such one */

    /* all of it is there after the power has been off */
    AG_CHECK_INT(power_on(), EU_OK);
    AG_CHECK_INT(profiles(), 2);
    AG_CHECK_INT(eu_card_enabled(&s_card), 1);
    AG_CHECK_STR(s_card.k.nick[1], "Moe");
    AG_CHECK_STR(waiting(), "EEDEE");

    /* a session is not: what a server signed before is nobody's now */
    AG_CHECK_INT(es10_hex("BF4106800101810100"), 0x9000);
    AG_CHECK(answer_is("BF4103810105"));

    /* off, away, and nothing left behind */
    AG_CHECK_INT(es10_hex("BF3211A00C5A0A980000000000000000208101FF"), 0x9000);
    AG_CHECK(answer_is("BF3203800100"));
    AG_CHECK_INT(eu_card_enabled(&s_card), -1);
    AG_CHECK_INT(es10_hex("BF330C5A0A98000000000000000020"), 0x9000);
    AG_CHECK(answer_is("BF3303800100"));
    AG_CHECK_INT(profiles(), 1);
    AG_CHECK_INT(files('P'), 2);
    AG_CHECK_STR(waiting(), "EEDEEDX");
    /* the place is used again, and the old name is not */
    AG_CHECK_INT(download(3, BAD_NONE, true), 0);
    AG_CHECK_STR(s_card.k.nick[1], "");
    AG_CHECK_INT(es10_hex("BF3404820205C0"), 0x9000); /* everything */
    AG_CHECK(answer_is("BF3403800100"));
    AG_CHECK_INT(files('P'), 0);
    AG_CHECK_INT(es10_hex("BF3404820205C0"), 0x9000);
    AG_CHECK(answer_is("BF3403800101"));

    /* more than there are places */
    for (uint8_t i = 1; i <= EU_PROFILES; i++) {
        AG_CHECK_INT(download(i, BAD_NONE, true), 0);
    }
    AG_CHECK_INT(download(9, BAD_NONE, true), 1210);
    AG_CHECK_INT(es10_hex("BF2D00"), 0x9000); /* 8 pictures in one answer */
    AG_CHECK(eu_tlv_only(s_ans, s_ans_n, 0xBF2D, &t) && s_ans_n > 8000);
    AG_CHECK_INT(notes(), EU_NOTES); /* the oldest gave way */
    AG_CHECK_INT(power_on(), EU_OK);
    AG_CHECK_INT(profiles(), EU_PROFILES);
}

/*
 * The power goes at every write in turn, the last one torn: during an
 * installation and during a switch.  Afterwards the card starts, a profile is
 * whole or absent, and at most one is on.
 */
static void test_power(void)
{
    int before = 0, after = 0, on0 = 0, on1 = 0;
    for (int k = 1; k < 40; k++) {
        memset(s_disk, 0, sizeof(s_disk));
        identity(&s_ci, s_own.priv);
        AG_CHECK_INT(power_on(), EU_OK);
        AG_CHECK_INT(download(1, BAD_NONE, true), 0);
        AG_CHECK_INT(eu_card_enable(&s_card, 0), 0);
        s_writes = k;
        (void)download(2, BAD_NONE, true);
        s_writes = -1;
        AG_CHECK_INT(power_on(), EU_OK);
        const int n = profiles();
        AG_CHECK(n == 1 || n == 2);
        AG_CHECK_INT(files('P'), 2 * n);
        before += n == 1;
        after += n == 2;
        AG_CHECK_INT(eu_card_enabled(&s_card), 0);
        for (int i = 0; i < n; i++) {
            AG_CHECK(eu_card_verify(&s_card, i));
        }
        if (n == 1) {
            AG_CHECK_INT(download(2, BAD_NONE, true), 0); /* and it can go on */
        }
        s_writes = k;
        (void)eu_card_enable(&s_card, 1);
        s_writes = -1;
        AG_CHECK_INT(power_on(), EU_OK);
        on0 += eu_card_enabled(&s_card) == 0;
        on1 += eu_card_enabled(&s_card) == 1;
        AG_CHECK_INT(profiles(), 2);
    }
    AG_CHECK(before > 3 && after > 3); /* both sides of the moment were seen */
    AG_CHECK(on0 > 0 && on1 > 0 && on0 + on1 == 39);
}

static void test_wire(void)
{
    static eu_wire_t r;
    uint8_t          f[EU_WIRE_MAX], b[EU_WIRE_PAYLOAD];
    uint32_t         len = 0, n;
    int              got = 0;

    memset(&r, 0, sizeof(r));
    /* CRC-16/CCITT-FALSE of "123456789" is 29B1 */
    n = eu_wire_frame(f, '1', '2', "", 0);
    AG_CHECK_INT(n, 8);
    (void)fill(b, sizeof(b));
    n = eu_wire_frame(f, 'A', 7, b, sizeof(b));
    AG_CHECK_INT(n, EU_WIRE_MAX);
    for (const char *p = "C:\\>eeuuu"; *p; p++) { /* what a console leaves */
        got += eu_wire_feed(&r, (uint8_t)*p, &len);
    }
    r.n = 0;
    for (uint32_t i = 0; i < n; i++) {
        const int k = eu_wire_feed(&r, f[i], &len);
        AG_CHECK(k == (i == n - 1));
        got += k;
    }
    AG_CHECK_INT(got, 1);
    AG_CHECK(len == sizeof(b) && r.b[2] == 'A' && r.b[3] == 7 &&
             memcmp(r.b + 6, b, len) == 0);
    got = 0;
    f[100] ^= 4;
    for (uint32_t i = 0; i < n; i++) {
        got += eu_wire_feed(&r, f[i], &len);
    }
    AG_CHECK(got == 0 && r.bad == 1);
    f[100] ^= 4; /* and the next one is heard */
    for (uint32_t i = 0; i < n; i++) {
        got += eu_wire_feed(&r, f[i], &len);
    }
    AG_CHECK_INT(got, 1);
}

void run_euicc_tests(void)
{
    s_rnd = 1;
    test_tlv();
    test_crypto();
    test_wire();
    test_x509();
    certify(&s_dpa, &s_ci, &s_ci, EU_ROLE_DP_AUTH, NULL, 1, false);
    certify(&s_dpb, &s_ci, &s_ci, EU_ROLE_DP_PB, NULL, 1, false);
    test_identity();
    test_apdu();
    test_refusals();
    test_life();
    test_power();
}
