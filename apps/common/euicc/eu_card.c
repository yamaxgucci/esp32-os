/*
 * eUICC - the card.  See eu_card.h.  Section numbers are those of SGP.22 v2.2.
 *
 * FILES
 *   IDENT.DAT          E0 { C0 CI, C1 EUM, C2 eUICC certificate, C3 the key }
 *   CARD0.DAT, CARD1   which profile is on, the counter, the nicknames; written
 *                      in turn, the newer whole one counts
 *   Pn.DAT             a profile: a header and its metadata.  Written last, so
 *                      a profile is there when this file is, and not before
 *   Pn.UPP             the package itself
 *   Nn.DAT             a notification nobody has collected yet
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include "eu_card.h"

#include <string.h>

#include "eu_x509.h"

#define MAGIC_CARD 0x31435545u /* EUC1 */
#define MAGIC_PROF 0x31505545u /* EUP1 */
#define MAGIC_NOTE 0x314E5545u /* EUN1 */

typedef struct {
    uint32_t magic;
    uint8_t  iccid[10], cls, pad;
    uint32_t size, size_crc;
    uint32_t meta;
    uint32_t crc; /* of this with crc 0, and of the metadata */
} prof_head_t;

typedef struct {
    uint32_t magic, seq;
    uint8_t  pir, event;
    uint16_t meta_off, meta_len, size;
    uint32_t crc; /* the same way */
} note_head_t;

enum { F_RAM = 0, F_IDENT = 1, F_PROF = 2, F_NOTE = F_PROF + EU_PROFILES };

static const uint8_t ISD_R[16] = {0xA0, 0x00, 0x00, 0x05, 0x59, 0x10,
                                  0x10, 0xFF, 0xFF, 0xFF, 0xFF, 0x89,
                                  0x00, 0x00, 0x01, 0x00};
static const uint8_t SVN[3] = {2, 2, 2};

/* The root SM-DS of SGP.26: an address that exists in no name server. */
static const char ROOT_DS[] = "testrootsmds.example.com";

/* ---- small things ------------------------------------------------------- */

static uint32_t crc32(uint32_t crc, const void *p, uint32_t n)
{
    const uint8_t *q = p;
    crc = ~crc;
    while (n-- > 0) {
        crc ^= *q++;
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static void name_of(char to[12], char kind, int i, const char *ext)
{
    uint32_t n = 0;
    to[n++] = kind;
    if (i >= 10) {
        to[n++] = (char)('0' + i / 10);
    }
    to[n++] = (char)('0' + i % 10);
    memcpy(to + n, ext, 5);
}

static void file_name(char to[12], int file)
{
    if (file == F_IDENT) {
        memcpy(to, "IDENT.DAT", 10);
    } else if (file < F_NOTE) {
        name_of(to, 'P', file - F_PROF, ".DAT");
    } else {
        name_of(to, 'N', file - F_NOTE, ".DAT");
    }
}

static bool get(eu_card_t *c, int file, uint32_t off, void *buf, uint32_t n)
{
    char name[12];
    file_name(name, file);
    return c->st->read(c->st->ctx, name, off, buf, n) == (int32_t)n;
}

static void drop(eu_card_t *c, char kind, int i, const char *ext)
{
    char name[12];
    name_of(name, kind, i, ext);
    if (c->st->size(c->st->ctx, name) >= 0) {
        c->st->remove(c->st->ctx, name);
    }
}

/* The TLV at `off` of a file: its head only. */
static uint32_t file_tlv(eu_card_t *c, int file, uint32_t off, uint32_t end,
                         uint32_t *tag, uint32_t *len)
{
    uint8_t        b[6];
    const uint32_t n = end - off < sizeof(b) ? end - off : sizeof(b);
    if (off >= end || !get(c, file, off, b, n)) {
        return 0;
    }
    const int h = eu_tlv_head(b, n, tag, len);
    return h > 0 && *len <= end - off - (uint32_t)h ? (uint32_t)h : 0;
}

/* ---- what is kept ------------------------------------------------------- */

static const char CARD_NAME[2][10] = {"CARD0.DAT", "CARD1.DAT"};

static bool state_save(eu_card_t *c)
{
    c->k.magic = MAGIC_CARD;
    c->k.gen++;
    c->k.crc = 0;
    c->k.crc = crc32(0, &c->k, sizeof(c->k));
    c->changes++;
    return c->st->write(c->st->ctx, CARD_NAME[c->k.gen & 1u], 0, &c->k,
                        sizeof(c->k));
}

static void state_load(eu_card_t *c)
{
    eu_state_t *t = (eu_state_t *)(void *)c->rsp;
    memset(&c->k, 0, sizeof(c->k));
    c->k.enabled = 0xFF;
    for (int i = 0; i < 2; i++) {
        if (c->st->read(c->st->ctx, CARD_NAME[i], 0, t, sizeof(*t)) !=
            (int32_t)sizeof(*t)) {
            continue;
        }
        const uint32_t crc = t->crc;
        t->crc = 0;
        if (t->magic == MAGIC_CARD && crc32(0, t, sizeof(*t)) == crc &&
            t->gen >= c->k.gen) {
            memcpy(&c->k, t, sizeof(*t));
            c->k.dp[EU_ADDR - 1] = 0;
            for (int p = 0; p < EU_PROFILES; p++) {
                c->k.nick[p][EU_NICK] = 0;
            }
        }
    }
}

static void profiles_load(eu_card_t *c)
{
    for (int i = 0; i < EU_PROFILES; i++) {
        eu_profile_t *p = &c->prof[i];
        prof_head_t   h;
        char          name[12];

        memset(p, 0, sizeof(*p));
        bool ok = get(c, F_PROF + i, 0, &h, sizeof(h)) &&
                  h.magic == MAGIC_PROF && h.meta <= EU_RSP_MAX &&
                  get(c, F_PROF + i, sizeof(h), c->rsp, h.meta);
        if (ok) {
            const uint32_t crc = h.crc;
            h.crc = 0;
            ok = crc32(crc32(0, &h, sizeof(h)), c->rsp, h.meta) == crc;
        }
        name_of(name, 'P', i, ".UPP");
        ok = ok && c->st->size(c->st->ctx, name) == (int32_t)h.size;
        if (!ok) { /* an installation cut short, or nothing at all */
            drop(c, 'P', i, ".DAT");
            drop(c, 'P', i, ".UPP");
            continue;
        }
        p->used = true;
        p->cls = h.cls;
        p->meta = (uint16_t)h.meta;
        p->size = h.size;
        memcpy(p->iccid, h.iccid, 10);
    }
    if (c->k.enabled < EU_PROFILES && !c->prof[c->k.enabled].used) {
        c->k.enabled = 0xFF;
    }
}

static void notes_load(eu_card_t *c)
{
    for (int i = 0; i < EU_NOTES; i++) {
        eu_note_t  *n = &c->note[i];
        note_head_t h;
        memset(n, 0, sizeof(*n));
        bool ok = get(c, F_NOTE + i, 0, &h, sizeof(h)) &&
                  h.magic == MAGIC_NOTE && h.size <= EU_RSP_MAX &&
                  get(c, F_NOTE + i, sizeof(h), c->rsp, h.size) &&
                  (uint32_t)h.meta_off + h.meta_len <= h.size;
        if (ok) {
            const uint32_t crc = h.crc;
            h.crc = 0;
            ok = crc32(crc32(0, &h, sizeof(h)), c->rsp, h.size) == crc;
        }
        if (!ok) {
            drop(c, 'N', i, ".DAT");
            continue;
        }
        n->used = true;
        n->pir = h.pir != 0;
        n->event = h.event;
        n->meta_off = h.meta_off;
        n->meta_len = h.meta_len;
        n->size = h.size;
        n->seq = h.seq;
        if (h.seq > c->k.seq) {
            c->k.seq = h.seq; /* the counter was not written in time */
        }
    }
}

/* Keeps `body`; when there is no place, in that of the oldest. */
static bool note_save(eu_card_t *c, bool pir, uint8_t event, uint32_t seq,
                      const uint8_t *body, uint32_t size, uint32_t meta_off,
                      uint32_t meta_len)
{
    int at = 0;
    for (int i = 0; i < EU_NOTES; i++) {
        if (!c->note[i].used) {
            at = i;
            break;
        }
        if (c->note[i].seq < c->note[at].seq) {
            at = i;
        }
    }
    eu_note_t  *n = &c->note[at];
    char        name[12];
    note_head_t h;
    memset(&h, 0, sizeof(h));
    h.magic = MAGIC_NOTE;
    h.seq = seq;
    h.pir = pir;
    h.event = event;
    h.meta_off = (uint16_t)meta_off;
    h.meta_len = (uint16_t)meta_len;
    h.size = (uint16_t)size;
    h.crc = crc32(crc32(0, &h, sizeof(h)), body, size);

    file_name(name, F_NOTE + at);
    n->used = c->st->write(c->st->ctx, name, 0, &h, sizeof(h)) &&
              c->st->write(c->st->ctx, name, sizeof(h), body, size);
    n->pir = pir;
    n->event = event;
    n->meta_off = h.meta_off;
    n->meta_len = h.meta_len;
    n->size = h.size;
    n->seq = seq;
    return n->used;
}

/* ---- identity ----------------------------------------------------------- */

/* 5F37 over one or two pieces of data. */
static bool sign(eu_card_t *c, const void *a, uint32_t an, const void *b,
                 uint32_t bn, uint8_t sig[64])
{
    ag_sha256_t s;
    uint8_t     h[32];
    eu_sha_init(&s);
    eu_sha_update(&s, a, an);
    if (bn > 0) {
        eu_sha_update(&s, b, bn);
    }
    eu_sha_final(&s, h);
    return eu_ec_sign(c->priv, h, sig);
}

static bool check(const uint8_t pub[64], const void *a, uint32_t an,
                  const void *b, uint32_t bn, const uint8_t *sig)
{
    ag_sha256_t s;
    uint8_t     h[32];
    eu_sha_init(&s);
    eu_sha_update(&s, a, an);
    if (bn > 0) {
        eu_sha_update(&s, b, bn);
    }
    eu_sha_final(&s, h);
    return eu_ec_verify(pub, h, sig);
}

static int hex(uint8_t ch)
{
    return ch >= '0' && ch <= '9' ? ch - '0' : -1;
}

static int ident_load(eu_card_t *c, const uint8_t pin[20])
{
    eu_tlv_t  all, ci, eum, own, key;
    eu_cert_t x;
    uint8_t   pub[64], ski[20];

    const int32_t n =
        c->st->read(c->st->ctx, "IDENT.DAT", 0, c->cmd, EU_CMD_MAX);
    if (n <= 0) {
        return EU_NO_IDENT;
    }
    if (!eu_tlv_only(c->cmd, (size_t)n, 0xE0, &all) ||
        !eu_tlv_find(all.v, all.len, 0xC0, &ci) ||
        !eu_tlv_find(all.v, all.len, 0xC1, &eum) ||
        !eu_tlv_find(all.v, all.len, 0xC2, &own) ||
        !eu_tlv_find(all.v, all.len, 0xC3, &key) || key.len != 32) {
        return EU_BAD_IDENT;
    }

    if (!eu_cert_parse(&x, ci.v, ci.len) || x.ski == NULL ||
        !eu_cert_is(&x, EU_ROLE_CI)) {
        return EU_BAD_IDENT;
    }
    if (memcmp(x.ski, pin, 20) != 0) {
        return EU_NOT_TEST;
    }
    if (!check(x.pub, x.tbs, x.tbs_len, NULL, 0, x.sig)) {
        return EU_BAD_IDENT;
    }
    memcpy(c->ci_ski, x.ski, 20);
    memcpy(c->ci_pub, x.pub, 64);

    if (!eu_cert_parse(&x, eum.v, eum.len) || x.ski == NULL || !x.ca ||
        !eu_cert_is(&x, EU_ROLE_EUM) ||
        !eu_cert_signed_by(&x, c->ci_pub, c->ci_ski)) {
        return EU_BAD_IDENT;
    }
    memcpy(pub, x.pub, 64);
    memcpy(ski, x.ski, 20);

    if (!eu_cert_parse(&x, own.v, own.len) || !eu_cert_is(&x, EU_ROLE_EUICC) ||
        !eu_cert_signed_by(&x, pub, ski) || x.serial_len != 32) {
        return EU_BAD_IDENT;
    }
    for (int i = 0; i < 16; i++) {
        const int a = hex(x.serial[2 * i]), b = hex(x.serial[2 * i + 1]);
        if (a < 0 || b < 0) {
            return EU_BAD_IDENT;
        }
        c->eid[i] = (uint8_t)(a << 4 | b);
    }
    /* The key is the certificate's when what it signs, the certificate
     * confirms. */
    uint8_t sig[64];
    memcpy(c->priv, key.v, 32);
    if (!sign(c, c->eid, 16, NULL, 0, sig) ||
        !check(x.pub, c->eid, 16, NULL, 0, sig)) {
        return EU_BAD_IDENT;
    }
    c->eum_off = (uint16_t)(eum.v - c->cmd);
    c->eum_len = (uint16_t)eum.len;
    c->cert_off = (uint16_t)(own.v - c->cmd);
    c->cert_len = (uint16_t)own.len;
    return EU_OK;
}

int eu_card_init(eu_card_t *c, const eu_store_t *st, const uint8_t pin[20])
{
    uint8_t probe[4];
    memset(c, 0, sizeof(*c));
    c->st = st;
    c->k.enabled = 0xFF;
    if (!eu_random(probe, sizeof(probe))) {
        return EU_NO_RANDOM;
    }
    const int r = ident_load(c, pin);
    eu_wipe(c->cmd, sizeof(c->cmd)); /* the key was in it */
    if (r != EU_OK) {
        return r;
    }
    state_load(c);
    profiles_load(c);
    notes_load(c);
    eu_card_reset(c);
    return EU_OK;
}

/* ---- the answer --------------------------------------------------------- */

static void rsp_begin(eu_card_t *c)
{
    eu_w_init(&c->w, c->rsp, EU_RSP_MAX);
    c->ram_done = c->rsp_pos = c->rsp_len = 0;
    c->nseg = 0;
}

static void seg_add(eu_card_t *c, int file, uint32_t off, uint32_t len)
{
    if (len == 0) {
        return;
    }
    if (c->nseg > 0) {
        eu_seg_t *l = &c->seg[c->nseg - 1];
        if (l->file == file && l->off + l->len == off) {
            l->len = (uint16_t)(l->len + len);
            return;
        }
    }
    if (c->nseg >= EU_SEGS || len > 0xFFFF) {
        c->w.bad = true;
        return;
    }
    c->seg[c->nseg++] = (eu_seg_t){off, (uint16_t)len, (uint8_t)file};
}

/* What was written to rsp[] since the last time becomes a piece. */
static void seg_ram(eu_card_t *c)
{
    seg_add(c, F_RAM, c->ram_done, c->w.n - c->ram_done);
    c->ram_done = c->w.n;
}

static void seg_file(eu_card_t *c, int file, uint32_t off, uint32_t len)
{
    seg_ram(c);
    seg_add(c, file, off, len);
}

/* All pieces from the `from`th on become the value of one TLV. */
static void seg_wrap(eu_card_t *c, uint32_t tag, uint32_t from)
{
    uint32_t len = 0;
    seg_ram(c);
    for (uint32_t i = from; i < c->nseg; i++) {
        len += c->seg[i].len;
    }
    if (c->nseg >= EU_SEGS) {
        c->w.bad = true;
        return;
    }
    const uint32_t at = c->w.n;
    eu_w_head(&c->w, tag, len);
    for (uint32_t i = c->nseg++; i > from; i--) {
        c->seg[i] = c->seg[i - 1];
    }
    c->seg[from] =
        (eu_seg_t){at, (uint16_t)(c->w.n - at), F_RAM};
    c->ram_done = c->w.n;
}

/* False: it did not fit, and there is no answer. */
static bool rsp_end(eu_card_t *c)
{
    seg_ram(c);
    if (c->w.bad) {
        rsp_begin(c);
        return false;
    }
    for (uint32_t i = 0; i < c->nseg; i++) {
        c->rsp_len += c->seg[i].len;
    }
    return true;
}

/* BFxx { tag number }, the answer of half the functions. */
static void rsp_code(eu_card_t *c, uint32_t outer, uint32_t tag, uint32_t v)
{
    rsp_begin(c);
    eu_w_uint(&c->w, tag, v);
    eu_w_close(&c->w, outer, 0);
    (void)rsp_end(c);
}

static uint32_t rsp_take(eu_card_t *c, uint8_t *to, uint32_t n)
{
    uint32_t pos = 0, got = 0;
    for (uint32_t i = 0; i < c->nseg && got < n; i++) {
        const eu_seg_t *s = &c->seg[i];
        if (c->rsp_pos + got < pos + s->len) {
            const uint32_t in = c->rsp_pos + got - pos;
            uint32_t       k = s->len - in;
            k = k < n - got ? k : n - got;
            if (s->file == F_RAM) {
                memcpy(to + got, c->rsp + s->off + in, k);
            } else if (!get(c, s->file, s->off + in, to + got, k)) {
                return 0;
            }
            got += k;
        }
        pos += s->len;
    }
    c->rsp_pos += got;
    return got;
}

/* ---- signatures and notifications --------------------------------------- */

/* A named bit string of DER, one bit set: none of the zeros after it. */
static void w_event(eu_w_t *w, uint32_t tag, uint8_t bit)
{
    uint8_t b[2] = {0, bit};
    while (b[0] < 7 && (bit >> b[0] & 1u) == 0) {
        b[0]++;
    }
    eu_w_tlv(w, tag, b, 2);
}

static void w_note_meta(eu_w_t *w, uint32_t seq, uint8_t event,
                        const void *addr, uint32_t addr_len,
                        const uint8_t *iccid)
{
    const uint32_t m = eu_w_open(w);
    eu_w_uint(w, 0x80, seq);
    w_event(w, 0x81, event);
    eu_w_tlv(w, 0x0C, addr, addr_len);
    if (iccid != NULL) {
        eu_w_tlv(w, 0x5A, iccid, 10);
    }
    eu_w_close(w, 0xBF2F, m);
}

static void note_other(eu_card_t *c, uint8_t event, const uint8_t *iccid,
                       const uint8_t *addr, uint32_t len)
{
    uint8_t b[280], sig[64];
    eu_w_t  w;
    eu_w_init(&w, b, sizeof(b));
    const uint32_t seq = ++c->k.seq;
    w_note_meta(&w, seq, event, addr, len, iccid);
    const uint32_t meta = w.n;
    if (w.bad || !sign(c, b, meta, NULL, 0, sig)) {
        return;
    }
    eu_w_tlv(&w, 0x5F37, sig, 64);
    if (!w.bad) {
        (void)note_save(c, false, event, seq, b, w.n, 0, meta);
    }
}

/* The metadata of a profile inside its file: where its TLVs start and end. */
static bool meta_range(eu_card_t *c, int slot, uint32_t *off, uint32_t *end)
{
    uint32_t       tag, len;
    const uint32_t at = sizeof(prof_head_t);
    const uint32_t h =
        file_tlv(c, F_PROF + slot, at, at + c->prof[slot].meta, &tag, &len);
    *off = at + h;
    *end = *off + len;
    return h != 0 && tag == 0xBF25;
}

/* One for everybody the metadata names for this event. */
static void notify(eu_card_t *c, int slot, uint8_t event)
{
    uint32_t off, end, tag, len, h;
    if (!meta_range(c, slot, &off, &end)) {
        return;
    }
    for (; (h = file_tlv(c, F_PROF + slot, off, end, &tag, &len)) != 0;
         off += h + len) {
        if (tag != 0xB6) {
            continue;
        }
        uint32_t       q = off + h, hq, ql, qt;
        const uint32_t qe = q + len;
        for (; (hq = file_tlv(c, F_PROF + slot, q, qe, &qt, &ql)) != 0;
             q += hq + ql) {
            uint8_t  bits[2] = {0}, addr[EU_ADDR];
            uint32_t r = q + hq, hr, rl, rt, an = 0;
            for (; (hr = file_tlv(c, F_PROF + slot, r, q + hq + ql, &rt,
                                  &rl)) != 0;
                 r += hr + rl) {
                if (rt == 0x80 && rl == 2) {
                    (void)get(c, F_PROF + slot, r + hr, bits, 2);
                } else if (rt == 0x81 && rl <= sizeof(addr) &&
                           get(c, F_PROF + slot, r + hr, addr, rl)) {
                    an = rl;
                }
            }
            /* The server that sent the profile learns of the installation
             * from its result. */
            if ((bits[1] & event) != 0 && an > 0 &&
                !(event == EU_INSTALL && an == c->s.addr_len &&
                  memcmp(addr, c->s.addr, an) == 0)) {
                note_other(c, event, c->prof[slot].iccid, addr, an);
            }
        }
    }
}

/* ---- ES10c: the state of a profile -------------------------------------- */

static bool there(const eu_card_t *c, int slot)
{
    return slot >= 0 && slot < EU_PROFILES && c->prof[slot].used;
}

int eu_card_enable(eu_card_t *c, int slot)
{
    if (!there(c, slot)) {
        return EU_ST_NOT_FOUND;
    }
    const int was = eu_card_enabled(c);
    if (was == slot) {
        return EU_ST_WRONG_STATE;
    }
    c->k.enabled = (uint8_t)slot;
    if (!state_save(c)) {
        c->k.enabled = was < 0 ? 0xFF : (uint8_t)was;
        return EU_ST_ERROR;
    }
    if (was >= 0) {
        notify(c, was, EU_DISABLE);
    }
    notify(c, slot, EU_ENABLE);
    (void)state_save(c);
    return EU_ST_OK;
}

int eu_card_disable(eu_card_t *c, int slot)
{
    if (!there(c, slot)) {
        return EU_ST_NOT_FOUND;
    }
    if (eu_card_enabled(c) != slot) {
        return EU_ST_WRONG_STATE;
    }
    c->k.enabled = 0xFF;
    if (!state_save(c)) {
        c->k.enabled = (uint8_t)slot;
        return EU_ST_ERROR;
    }
    notify(c, slot, EU_DISABLE);
    (void)state_save(c);
    return EU_ST_OK;
}

static void erase(eu_card_t *c, int slot)
{
    notify(c, slot, EU_DELETE);
    drop(c, 'P', slot, ".DAT"); /* first: without it there is no profile */
    drop(c, 'P', slot, ".UPP");
    c->prof[slot].used = false;
    memset(c->k.nick[slot], 0, sizeof(c->k.nick[slot]));
    if (eu_card_enabled(c) == slot) {
        c->k.enabled = 0xFF;
    }
}

int eu_card_delete(eu_card_t *c, int slot)
{
    if (!there(c, slot)) {
        return EU_ST_NOT_FOUND;
    }
    if (eu_card_enabled(c) == slot) {
        return EU_ST_WRONG_STATE;
    }
    erase(c, slot);
    return state_save(c) ? EU_ST_OK : EU_ST_ERROR;
}

static void isdp_aid(uint8_t to[16], int slot)
{
    memcpy(to, ISD_R, 16);
    to[14] = (uint8_t)(0x10 + slot);
}

/* 4F or 5A to a slot. */
static int find_profile(const eu_card_t *c, const eu_tlv_t *id)
{
    for (int i = 0; i < EU_PROFILES; i++) {
        uint8_t aid[16];
        isdp_aid(aid, i);
        if (c->prof[i].used &&
            ((id->tag == 0x5A && id->len == 10 &&
              memcmp(id->v, c->prof[i].iccid, 10) == 0) ||
             (id->tag == 0x4F && id->len == 16 &&
              memcmp(id->v, aid, 16) == 0))) {
            return i;
        }
    }
    return -1;
}

static void f_state(eu_card_t *c, const eu_tlv_t *t)
{
    eu_tlv_t id;
    int      slot = -1;
    if (t->tag == 0xBF33) {
        if (eu_tlv_find(t->v, t->len, 0x5A, &id) ||
            eu_tlv_find(t->v, t->len, 0x4F, &id)) {
            slot = find_profile(c, &id);
        }
    } else if (eu_tlv_find(t->v, t->len, 0xA0, &id) &&
               eu_tlv_only(id.v, id.len, id.len > 0 ? id.v[0] : 0, &id)) {
        slot = find_profile(c, &id);
    }
    const int r = t->tag == 0xBF31   ? eu_card_enable(c, slot)
                  : t->tag == 0xBF32 ? eu_card_disable(c, slot)
                                     : eu_card_delete(c, slot);
    rsp_code(c, t->tag, 0x80, (uint32_t)r);
}

static void f_reset_memory(eu_card_t *c, const eu_tlv_t *t)
{
    eu_tlv_t o;
    bool     any = false;
    if (!eu_tlv_find(t->v, t->len, 0x82, &o) || o.len != 2) {
        rsp_code(c, t->tag, 0x80, 127);
        return;
    }
    for (int i = 0; i < EU_PROFILES; i++) {
        if (c->prof[i].used &&
            (o.v[1] & (c->prof[i].cls == 0 ? 0x40 : 0x80)) != 0) {
            erase(c, i);
            any = true;
        }
    }
    if ((o.v[1] & 0x20) != 0 && c->k.dp[0] != 0) {
        memset(c->k.dp, 0, sizeof(c->k.dp));
        any = true;
    }
    rsp_code(c, t->tag, 0x80, !any ? 1u : state_save(c) ? 0u : 127u);
}

static void f_nickname(eu_card_t *c, const eu_tlv_t *t)
{
    eu_tlv_t id, nick;
    uint32_t r = 127;
    if (eu_tlv_find(t->v, t->len, 0x5A, &id) &&
        eu_tlv_find(t->v, t->len, 0x90, &nick) && nick.len <= EU_NICK) {
        const int slot = find_profile(c, &id);
        r = 1;
        if (slot >= 0) {
            memset(c->k.nick[slot], 0, sizeof(c->k.nick[slot]));
            memcpy(c->k.nick[slot], nick.v, nick.len);
            r = state_save(c) ? 0 : 127;
        }
    }
    rsp_code(c, t->tag, 0x80, r);
}

static const uint32_t SHOWN[] = {0x5A, 0x4F, 0x9F70, 0x90, 0x91,
                                 0x92, 0x93, 0x94,   0x95};

/* Is this tag asked for: in a tag list (5C), or among the usual ones. */
static bool wanted(const eu_tlv_t *list, uint32_t tag)
{
    if (list == NULL) {
        for (uint32_t i = 0; i < sizeof(SHOWN) / sizeof(SHOWN[0]); i++) {
            if (SHOWN[i] == tag) {
                return true;
            }
        }
        return false;
    }
    for (uint32_t i = 0; i < list->len;) {
        uint32_t t = list->v[i++];
        if ((t & 0x1Fu) == 0x1Fu) {
            while (i < list->len) {
                t = t << 8 | list->v[i];
                if ((list->v[i++] & 0x80) == 0) {
                    break;
                }
            }
        }
        if (t == tag) {
            return true;
        }
    }
    return false;
}

static void one_profile(eu_card_t *c, int slot, const eu_tlv_t *list)
{
    const uint32_t from = c->nseg;
    uint8_t        aid[16];
    uint32_t       off, end, tag, len, h;
    bool           cls = false;

    if (wanted(list, 0x5A)) {
        eu_w_tlv(&c->w, 0x5A, c->prof[slot].iccid, 10);
    }
    if (wanted(list, 0x4F)) {
        isdp_aid(aid, slot);
        eu_w_tlv(&c->w, 0x4F, aid, 16);
    }
    if (wanted(list, 0x9F70)) {
        eu_w_uint(&c->w, 0x9F70, eu_card_enabled(c) == slot);
    }
    if (wanted(list, 0x90) && c->k.nick[slot][0] != 0) {
        eu_w_tlv(&c->w, 0x90, c->k.nick[slot],
                 (uint32_t)strlen(c->k.nick[slot]));
    }
    if (meta_range(c, slot, &off, &end)) {
        for (; (h = file_tlv(c, F_PROF + slot, off, end, &tag, &len)) != 0;
             off += h + len) {
            if (tag != 0x5A && wanted(list, tag)) {
                seg_file(c, F_PROF + slot, off, h + len);
            }
            cls = cls || tag == 0x95;
        }
    }
    if (!cls && wanted(list, 0x95)) {
        eu_w_uint(&c->w, 0x95, 2);
    }
    seg_wrap(c, 0xE3, from);
}

static void f_profiles(eu_card_t *c, const eu_tlv_t *t)
{
    eu_tlv_t crit, id, list;
    bool     all = true, tags;
    int      only = -1;
    uint32_t cls = 256;

    if (eu_tlv_find(t->v, t->len, 0xA0, &crit)) {
        all = false;
        const uint8_t *p = crit.v;
        if (eu_tlv_next(&p, crit.v + crit.len, &id) != 1) {
            rsp_code(c, t->tag, 0x81, 1);
            return;
        }
        if (id.tag == 0x95) {
            (void)eu_tlv_uint(&id, &cls);
        } else {
            only = find_profile(c, &id);
        }
    }
    tags = eu_tlv_find(t->v, t->len, 0x5C, &list);
    rsp_begin(c);
    for (int i = 0; i < EU_PROFILES; i++) {
        if (c->prof[i].used && (all || i == only || c->prof[i].cls == cls)) {
            one_profile(c, i, tags ? &list : NULL);
        }
    }
    seg_wrap(c, 0xA0, 0);
    seg_wrap(c, 0xBF2D, 0);
    if (!rsp_end(c)) {
        rsp_code(c, t->tag, 0x81, 127);
    }
}

/* ---- ES10a and the plain questions -------------------------------------- */

static void w_ci_list(eu_card_t *c, uint32_t tag)
{
    const uint32_t m = eu_w_open(&c->w);
    eu_w_tlv(&c->w, 0x04, c->ci_ski, 20);
    eu_w_close(&c->w, tag, m);
}

static void w_info1(eu_card_t *c)
{
    const uint32_t m = eu_w_open(&c->w);
    eu_w_tlv(&c->w, 0x82, SVN, 3);
    w_ci_list(c, 0xA9);
    w_ci_list(c, 0xAA);
    eu_w_close(&c->w, 0xBF20, m);
}

static void w_info2(eu_card_t *c)
{
    static const uint8_t pkg[3] = {2, 3, 1}, fw[3] = {1, 0, 0};
    static const uint8_t none[1] = {0}, rsp[2] = {4, 0x90}, pp[3] = {1, 0, 0};
    eu_w_t        *w = &c->w;
    const uint32_t m = eu_w_open(w);
    uint32_t       n = 0;

    eu_w_tlv(w, 0x81, pkg, 3);
    eu_w_tlv(w, 0x82, SVN, 3);
    eu_w_tlv(w, 0x83, fw, 3);
    const uint32_t r = eu_w_open(w);
    eu_w_uint(w, 0x81, 0); /* installed applications */
    eu_w_uint(w, 0x82, c->st->room(c->st->ctx));
    eu_w_uint(w, 0x83, EU_CMD_MAX);
    eu_w_close(w, 0x84, r);
    /* No USIM, no algorithm: this card runs nothing, and says so. */
    eu_w_tlv(w, 0x85, none, 1);
    for (int i = 0; i < EU_PROFILES; i++) {
        n += c->prof[i].used;
    }
    /* additionalProfile while there is a place, and testProfileSupport */
    if (n < EU_PROFILES) {
        eu_w_tlv(w, 0x88, rsp, 2);
    } else {
        eu_w_tlv(w, 0x88, "\x04\x10", 2);
    }
    w_ci_list(c, 0xA9);
    w_ci_list(c, 0xAA);
    eu_w_tlv(w, 0x04, pp, 3);
    eu_w_tlv(w, 0x0C, "ARGONOS-TEST", 12);
    eu_w_close(w, 0xBF22, m);
}

static void f_addresses(eu_card_t *c)
{
    rsp_begin(c);
    if (c->k.dp[0] != 0) {
        eu_w_tlv(&c->w, 0x80, c->k.dp, (uint32_t)strlen(c->k.dp));
    }
    eu_w_tlv(&c->w, 0x81, ROOT_DS, sizeof(ROOT_DS) - 1);
    eu_w_close(&c->w, 0xBF3C, 0);
    (void)rsp_end(c);
}

static void f_set_address(eu_card_t *c, const eu_tlv_t *t)
{
    eu_tlv_t a;
    uint32_t r = 127;
    if (eu_tlv_find(t->v, t->len, 0x80, &a) && a.len < EU_ADDR) {
        memset(c->k.dp, 0, sizeof(c->k.dp));
        memcpy(c->k.dp, a.v, a.len);
        r = state_save(c) ? 0 : 127;
    }
    rsp_code(c, t->tag, 0x80, r);
}

/* ---- ES10b: notifications ----------------------------------------------- */

/* The waiting ones in the order they happened; false for one not asked for. */
static int next_note(const eu_card_t *c, uint32_t after)
{
    int at = -1;
    for (int i = 0; i < EU_NOTES; i++) {
        if (c->note[i].used && c->note[i].seq > after &&
            (at < 0 || c->note[i].seq < c->note[at].seq)) {
            at = i;
        }
    }
    return at;
}

static void f_notes(eu_card_t *c, const eu_tlv_t *t)
{
    const bool whole = t->tag == 0xBF2B;
    eu_tlv_t   crit, x;
    uint32_t   seq = 0, found = 0;
    uint8_t    mask = 0xF0;
    bool       one = false, bad = false;

    if (whole) {
        if (eu_tlv_find(t->v, t->len, 0xA0, &crit)) {
            if (eu_tlv_find(crit.v, crit.len, 0x80, &x)) {
                one = true;
                bad = !eu_tlv_uint(&x, &seq);
            } else if (eu_tlv_find(crit.v, crit.len, 0x81, &x) && x.len == 2) {
                mask = x.v[1];
            } else {
                bad = true;
            }
        }
    } else if (eu_tlv_find(t->v, t->len, 0x81, &x)) {
        bad = x.len != 2;
        mask = bad ? 0 : x.v[1];
    }
    if (bad) {
        rsp_code(c, t->tag, 0x81, 127);
        return;
    }

    rsp_begin(c);
    uint32_t after = 0;
    for (int i; (i = next_note(c, after)) >= 0;) {
        const eu_note_t *n = &c->note[i];
        after = n->seq;
        if (one ? n->seq != seq : (n->event & mask) == 0) {
            continue;
        }
        found++;
        if (!whole) {
            seg_file(c, F_NOTE + i, sizeof(note_head_t) + n->meta_off,
                     n->meta_len);
        } else if (n->pir) {
            seg_file(c, F_NOTE + i, sizeof(note_head_t), n->size);
        } else {
            const uint32_t from = c->nseg;
            seg_file(c, F_NOTE + i, sizeof(note_head_t), n->size);
            seg_file(c, F_IDENT, c->cert_off, c->cert_len);
            seg_file(c, F_IDENT, c->eum_off, c->eum_len);
            seg_wrap(c, 0x30, from);
        }
    }
    if (one && found == 0) {
        rsp_code(c, t->tag, 0x81, 1); /* noResultAvailable */
        return;
    }
    seg_wrap(c, 0xA0, 0);
    seg_wrap(c, t->tag, 0);
    if (!rsp_end(c)) {
        rsp_code(c, t->tag, 0x81, 127);
    }
}

static void f_note_sent(eu_card_t *c, const eu_tlv_t *t)
{
    eu_tlv_t x;
    uint32_t seq, r = 127;
    if (eu_tlv_find(t->v, t->len, 0x80, &x) && eu_tlv_uint(&x, &seq)) {
        r = 1;
        for (int i = 0; i < EU_NOTES; i++) {
            if (c->note[i].used && c->note[i].seq == seq) {
                c->note[i].used = false;
                drop(c, 'N', i, ".DAT");
                c->changes++;
                r = 0;
            }
        }
    }
    rsp_code(c, t->tag, 0x80, r);
}

/* ---- ES10b: the two ends make sure of each other ------------------------ */

static void session_drop(eu_card_t *c)
{
    if (c->s.state == EU_S_LOADING && c->s.stage >= 3) {
        drop(c, 'P', c->s.slot, ".UPP");
    }
    eu_wipe(&c->s, sizeof(c->s));
}

static void f_challenge(eu_card_t *c)
{
    session_drop(c);
    rsp_begin(c);
    if (!eu_random(c->s.challenge, 16)) {
        return; /* no answer is better than a known one */
    }
    c->s.state = EU_S_CHALLENGE;
    eu_w_tlv(&c->w, 0x80, c->s.challenge, 16);
    eu_w_close(&c->w, 0xBF2E, 0);
    (void)rsp_end(c);
}

/* BFxx { A1 { 80 transaction, 02 code } } */
static void rsp_refuse(eu_card_t *c, uint32_t tag, const uint8_t *tid,
                       uint32_t tid_len, uint32_t code)
{
    rsp_begin(c);
    eu_w_tlv(&c->w, 0x80, tid, tid_len);
    eu_w_uint(&c->w, 0x02, code);
    eu_w_close(&c->w, 0xA1, 0);
    eu_w_close(&c->w, tag, 0);
    (void)rsp_end(c);
}

/* AuthenticateServer, 5.7.13.  0 when all is well, else the error code. */
static uint32_t auth_server(eu_card_t *c, const eu_tlv_t *t)
{
    eu_tlv_t       s1, sig, ci, cert, ctx, x;
    eu_cert_t      dp;
    eu_session_t  *s = &c->s;
    const uint8_t *p = t->v, *end = t->v + t->len;
    uint8_t        was[16];

    if (eu_tlv_next(&p, end, &s1) != 1 || s1.tag != 0x30 ||
        !eu_tlv_find(s1.v, s1.len, 0x80, &x) || x.len < 1 || x.len > 16) {
        return 127;
    }
    memcpy(s->tid, x.v, x.len);
    s->tid_len = (uint8_t)x.len;
    if (eu_tlv_next(&p, end, &sig) != 1 || sig.tag != 0x5F37 ||
        sig.len != 64 || eu_tlv_next(&p, end, &ci) != 1 || ci.tag != 0x04 ||
        eu_tlv_next(&p, end, &cert) != 1 || cert.tag != 0x30 ||
        eu_tlv_next(&p, end, &ctx) != 1 || ctx.tag != 0xA0 || p != end) {
        return 127;
    }
    if (s->state != EU_S_CHALLENGE) {
        return 4; /* noSessionContext */
    }
    s->state = EU_S_NONE; /* a challenge is good for one attempt */
    if (ci.len != 20 || memcmp(ci.v, c->ci_ski, 20) != 0) {
        return 7; /* ciPKUnknown */
    }
    if (!eu_cert_parse(&dp, cert.all, cert.all_len) ||
        !eu_cert_signed_by(&dp, c->ci_pub, c->ci_ski) ||
        (dp.usage & EU_KU_SIGN) == 0) {
        return 1; /* invalidCertificate */
    }
    if ((!eu_cert_is(&dp, EU_ROLE_DP_AUTH) &&
         !eu_cert_is(&dp, EU_ROLE_DS_AUTH)) ||
        dp.oid_len == 0 || dp.oid_len > sizeof(s->oid)) {
        return 5; /* invalidOid */
    }
    if (!check(dp.pub, s1.all, s1.all_len, NULL, 0, sig.v)) {
        return 2; /* invalidSignature */
    }
    memcpy(was, s->challenge, 16);
    if (!eu_tlv_find(s1.v, s1.len, 0x81, &x) || x.len != 16 ||
        !eu_same(x.v, was, 16)) {
        return 6; /* euiccChallengeMismatch */
    }
    eu_tlv_t addr, theirs;
    if (!eu_tlv_find(s1.v, s1.len, 0x83, &addr) || addr.len > EU_ADDR ||
        !eu_tlv_find(s1.v, s1.len, 0x84, &theirs) || theirs.len != 16) {
        return 127;
    }
    memcpy(s->addr, addr.v, addr.len);
    s->addr_len = (uint8_t)addr.len;
    memcpy(s->oid, dp.oid, dp.oid_len);
    s->oid_len = (uint8_t)dp.oid_len;

    rsp_begin(c);
    eu_w_tlv(&c->w, 0x80, s->tid, s->tid_len);
    eu_w_tlv(&c->w, 0x83, s->addr, s->addr_len);
    eu_w_tlv(&c->w, 0x84, theirs.v, 16);
    w_info2(c);
    eu_w_raw(&c->w, ctx.all, ctx.all_len);
    eu_w_close(&c->w, 0x30, 0);
    if (c->w.bad || !sign(c, c->rsp, c->w.n, NULL, 0, s->sig1)) {
        return 127;
    }
    eu_w_tlv(&c->w, 0x5F37, s->sig1, 64);
    seg_file(c, F_IDENT, c->cert_off, c->cert_len);
    seg_file(c, F_IDENT, c->eum_off, c->eum_len);
    seg_wrap(c, 0xA0, 0);
    seg_wrap(c, 0xBF38, 0);
    if (!rsp_end(c)) {
        return 127;
    }
    s->state = EU_S_AUTH;
    return 0;
}

/* PrepareDownload, 5.7.5. */
static uint32_t prepare(eu_card_t *c, const eu_tlv_t *t)
{
    eu_tlv_t       s2, sig, cc, cert, x;
    eu_cert_t      dp;
    eu_session_t  *s = &c->s;
    const uint8_t *p = t->v, *end = t->v + t->len;
    uint8_t        head[3] = {0x5F, 0x37, 0x40}, own[64 + 3];

    if (s->state != EU_S_AUTH) {
        return 4;
    }
    if (eu_tlv_next(&p, end, &s2) != 1 || s2.tag != 0x30 ||
        eu_tlv_next(&p, end, &sig) != 1 || sig.tag != 0x5F37 ||
        sig.len != 64 || eu_tlv_next(&p, end, &cc) != 1) {
        return 127;
    }
    cert = cc;
    if (cc.tag == 0x04 && eu_tlv_next(&p, end, &cert) != 1) {
        return 127;
    }
    if (cert.tag != 0x30 || p != end) {
        return 127;
    }
    if (!eu_cert_parse(&dp, cert.all, cert.all_len) ||
        !eu_cert_signed_by(&dp, c->ci_pub, c->ci_ski) ||
        !eu_cert_is(&dp, EU_ROLE_DP_PB) || (dp.usage & EU_KU_SIGN) == 0 ||
        /* the same server that has just been authenticated */
        dp.oid_len != s->oid_len || memcmp(dp.oid, s->oid, s->oid_len) != 0) {
        return 1;
    }
    memcpy(own, head, 3);
    memcpy(own + 3, s->sig1, 64);
    if (!check(dp.pub, s2.all, s2.all_len, own, sizeof(own), sig.v)) {
        return 2;
    }
    if (!eu_tlv_find(s2.v, s2.len, 0x80, &x) || x.len != s->tid_len ||
        memcmp(x.v, s->tid, x.len) != 0) {
        return 5; /* invalidTransactionId */
    }
    const bool need =
        eu_tlv_find(s2.v, s2.len, 0x01, &x) && x.len == 1 && x.v[0] != 0;
    if (need != (cc.tag == 0x04) || (need && cc.len != 32)) {
        return 127;
    }
    if (!eu_ec_keypair(s->ot_priv, s->ot_pub)) {
        return 127;
    }
    memcpy(s->dp_pub, dp.pub, 64);

    rsp_begin(c);
    eu_w_tlv(&c->w, 0x80, s->tid, s->tid_len);
    eu_w_head(&c->w, 0x5F49, 65);
    eu_w_raw(&c->w, "\x04", 1);
    eu_w_raw(&c->w, s->ot_pub, 64);
    if (need) {
        eu_w_tlv(&c->w, 0x04, cc.v, 32);
    }
    eu_w_close(&c->w, 0x30, 0);
    uint8_t mine[64];
    if (c->w.bad ||
        !sign(c, c->rsp, c->w.n, sig.all, sig.all_len, mine)) {
        return 127;
    }
    eu_w_tlv(&c->w, 0x5F37, mine, 64);
    eu_w_close(&c->w, 0xA0, 0);
    eu_w_close(&c->w, 0xBF21, 0);
    if (!rsp_end(c)) {
        return 127;
    }
    s->state = EU_S_PREPARED;
    return 0;
}

static void f_auth(eu_card_t *c, const eu_tlv_t *t)
{
    c->s.tid_len = 0;
    const uint32_t e = auth_server(c, t);
    if (e != 0) {
        rsp_refuse(c, t->tag, c->s.tid, c->s.tid_len, e);
        session_drop(c);
    }
}

static void f_prepare(eu_card_t *c, const eu_tlv_t *t)
{
    const uint32_t e = prepare(c, t);
    if (e != 0) {
        rsp_refuse(c, t->tag, c->s.tid, c->s.tid_len, e);
    }
}

static void f_cancel(eu_card_t *c, const eu_tlv_t *t)
{
    eu_session_t *s = &c->s;
    eu_tlv_t      tid, why;
    uint8_t       sig[64];
    uint32_t      reason;

    if (s->state < EU_S_AUTH || !eu_tlv_find(t->v, t->len, 0x80, &tid) ||
        tid.len != s->tid_len || memcmp(tid.v, s->tid, tid.len) != 0) {
        rsp_code(c, t->tag, 0x81, 5);
        return;
    }
    rsp_begin(c);
    if (!eu_tlv_find(t->v, t->len, 0x81, &why) || !eu_tlv_uint(&why, &reason)) {
        rsp_code(c, t->tag, 0x81, 127);
        return;
    }
    eu_w_tlv(&c->w, 0x80, s->tid, s->tid_len);
    eu_w_tlv(&c->w, 0x81, s->oid, s->oid_len);
    eu_w_uint(&c->w, 0x82, reason);
    eu_w_close(&c->w, 0x30, 0);
    if (!sign(c, c->rsp, c->w.n, NULL, 0, sig)) {
        rsp_code(c, t->tag, 0x81, 127);
        return;
    }
    eu_w_tlv(&c->w, 0x5F37, sig, 64);
    eu_w_close(&c->w, 0xA0, 0);
    eu_w_close(&c->w, 0xBF41, 0);
    (void)rsp_end(c);
    session_drop(c);
}

/* ---- ES8+: the bound profile package ------------------------------------ */

/* bppCommandId and errorReason of 5.7.6 */
enum { B_CHANNEL, B_CONFIGURE, B_METADATA, B_METADATA2, B_KEYS, B_LOAD };
enum {
    R_INPUT = 1,
    R_SIGNATURE = 2,
    R_TRANSACTION = 3,
    R_CRT = 4,
    R_OPERATION = 5,
    R_STRUCTURE = 7,
    R_SECURITY = 8,
    R_ICCID_EXISTS = 9,
    R_MEMORY = 10,
    R_ELEMENTS = 12,
    R_MISMATCH = 13,
    R_PPR = 15,
};

/* Tells the server how it ended: the answer, and a notification (BF37). */
static void result(eu_card_t *c, int slot, uint32_t command, uint32_t reason)
{
    eu_session_t *s = &c->s;
    uint8_t       sig[64];

    const uint32_t seq = ++c->k.seq;
    rsp_begin(c);
    eu_w_tlv(&c->w, 0x80, s->tid, s->tid_len);
    const uint32_t meta = c->w.n;
    w_note_meta(&c->w, seq, EU_INSTALL, s->addr, s->addr_len,
                s->have_iccid ? s->iccid : NULL);
    const uint32_t meta_len = c->w.n - meta;
    eu_w_tlv(&c->w, 0x06, s->oid, s->oid_len);
    const uint32_t f = eu_w_open(&c->w);
    if (slot >= 0) {
        /* EUICCResponse { peStatus { status ok } } */
        static const uint8_t fine[] = {0x30, 0x07, 0xA0, 0x05, 0x30,
                                       0x03, 0x80, 0x01, 0x00};
        uint8_t aid[16];
        isdp_aid(aid, slot);
        eu_w_tlv(&c->w, 0x4F, aid, 16);
        eu_w_tlv(&c->w, 0x04, fine, sizeof(fine));
        eu_w_close(&c->w, 0xA0, f);
    } else {
        eu_w_uint(&c->w, 0x80, command);
        eu_w_uint(&c->w, 0x81, reason);
        eu_w_close(&c->w, 0xA1, f);
    }
    eu_w_close(&c->w, 0xA2, f);
    const uint32_t inner = c->w.n;
    eu_w_close(&c->w, 0xBF27, 0);
    const uint32_t data = c->w.n;
    if (!sign(c, c->rsp, data, NULL, 0, sig)) {
        rsp_begin(c);
        return;
    }
    eu_w_tlv(&c->w, 0x5F37, sig, 64);
    const uint32_t body = c->w.n;
    eu_w_close(&c->w, 0xBF37, 0);
    if (!c->w.bad) {
        (void)note_save(c, true, EU_INSTALL, seq, c->rsp, c->w.n,
                        meta + (data - inner) + (c->w.n - body), meta_len);
    }
    (void)rsp_end(c);
}

static void fail(eu_card_t *c, uint32_t command, uint32_t reason)
{
    c->fault = (int)(command << 8 | reason);
    if (c->s.stage >= 3) {
        drop(c, 'P', c->s.slot, ".UPP");
        c->s.stage = 0;
    }
    result(c, -1, command, reason);
    session_drop(c);
    (void)state_save(c);
}

/* InitialiseSecureChannel, 5.5.1.  0 or an error reason. */
static uint32_t secure_channel(eu_card_t *c, const eu_tlv_t *t)
{
    eu_session_t  *s = &c->s;
    eu_tlv_t       op, tid, crt, key, sig, x;
    const uint8_t *p = t->v, *end = t->v + t->len;
    uint8_t        own[3 + 65], z[32], k[48], info[2 + 1 + 16 + 1 + 16];

    if (eu_tlv_next(&p, end, &op) != 1 || op.tag != 0x82 ||
        eu_tlv_next(&p, end, &tid) != 1 || tid.tag != 0x80 ||
        eu_tlv_next(&p, end, &crt) != 1 || crt.tag != 0xA6 ||
        eu_tlv_next(&p, end, &key) != 1 || key.tag != 0x5F49 ||
        key.len != 65 || key.v[0] != 4 || eu_tlv_next(&p, end, &sig) != 1 ||
        sig.tag != 0x5F37 || sig.len != 64 || p != end) {
        return R_INPUT;
    }
    own[0] = 0x5F;
    own[1] = 0x49;
    own[2] = 65;
    own[3] = 4;
    memcpy(own + 4, s->ot_pub, 64);
    if (!check(s->dp_pub, t->v, (uint32_t)(sig.all - t->v), own, sizeof(own),
               sig.v)) {
        return R_SIGNATURE;
    }
    if (op.len != 1 || op.v[0] != 1) {
        return R_OPERATION;
    }
    if (tid.len != s->tid_len || memcmp(tid.v, s->tid, tid.len) != 0) {
        return R_TRANSACTION;
    }
    /* AES, 16 bytes, and whatever the host calls itself */
    info[0] = 0x88;
    info[1] = 0x10;
    if (!eu_tlv_find(crt.v, crt.len, 0x80, &x) || x.len != 1 ||
        x.v[0] != info[0] || !eu_tlv_find(crt.v, crt.len, 0x81, &x) ||
        x.len != 1 || x.v[0] != info[1] ||
        !eu_tlv_find(crt.v, crt.len, 0x84, &x) || x.len < 1 || x.len > 16) {
        return R_CRT;
    }
    uint32_t n = 2;
    info[n++] = (uint8_t)x.len;
    memcpy(info + n, x.v, x.len);
    n += x.len;
    info[n++] = 16;
    memcpy(info + n, c->eid, 16);
    n += 16;

    const bool ok = eu_ec_ecdh(s->ot_priv, key.v + 1, z);
    eu_wipe(s->ot_priv, sizeof(s->ot_priv)); /* once, and never again */
    if (!ok) {
        return R_INPUT;
    }
    eu_x963_kdf(z, 32, info, n, k, sizeof(k));
    eu_bsp_keys(&s->bsp, k + 16, k + 32, k);
    eu_wipe(z, sizeof(z));
    eu_wipe(k, sizeof(k));
    return 0;
}

/* All of BF25 is in rsp[]. */
static uint32_t metadata_done(eu_card_t *c)
{
    eu_session_t *s = &c->s;
    eu_tlv_t      m, x;
    if (!eu_tlv_only(c->rsp, s->meta, 0xBF25, &m) ||
        !eu_tlv_find(m.v, m.len, 0x5A, &x) || x.len != 10) {
        return R_INPUT;
    }
    memcpy(s->iccid, x.v, 10);
    s->have_iccid = true;
    if ((eu_tlv_find(m.v, m.len, 0x91, &x) && x.len > 32) ||
        (eu_tlv_find(m.v, m.len, 0x92, &x) && x.len > 64)) {
        return R_INPUT;
    }
    if (eu_tlv_find(m.v, m.len, 0x5A, &x) && find_profile(c, &x) >= 0) {
        return R_ICCID_EXISTS;
    }
    /* No operator is trusted with a rule here: the table of them is empty. */
    if (eu_tlv_find(m.v, m.len, 0x99, &x)) {
        for (uint32_t i = 1; i < x.len; i++) {
            if (x.v[i] != 0) {
                return R_PPR;
            }
        }
    }
    int slot = -1;
    for (int i = EU_PROFILES; i-- > 0;) {
        slot = c->prof[i].used ? slot : i;
    }
    if (slot < 0) {
        return R_MEMORY;
    }
    s->slot = (uint8_t)slot;
    return 0;
}

/*
 * The package is a row of profile elements, each a TLV: a header first, an end
 * last.  They go by in pieces that begin and end anywhere.
 */
static uint32_t elements(eu_card_t *c, const uint8_t *p, uint32_t n)
{
    eu_session_t *s = &c->s;
    while (n > 0) {
        if (s->pe_left == 0) {
            uint32_t tag, len;
            if (s->pe_count > 0 && s->pe_tag == 0xAA) {
                return R_ELEMENTS; /* something after the end */
            }
            s->pe_head[s->pe_have++] = *p++;
            n--;
            const int h = eu_tlv_head(s->pe_head, s->pe_have, &tag, &len);
            if (h < 0 || (h == 0 && s->pe_have == sizeof(s->pe_head))) {
                return R_ELEMENTS;
            }
            if (h == 0) {
                continue;
            }
            if (s->pe_count == 0 && tag != 0xA0) {
                return R_ELEMENTS; /* must be the header */
            }
            s->pe_have = 0;
            s->pe_count++;
            s->pe_tag = tag;
            s->pe_left = len;
            continue;
        }
        const uint32_t k = n < s->pe_left ? n : s->pe_left;
        if (s->pe_count == 1) {
            uint32_t m = sizeof(s->pe_first) - s->pe_first_n;
            m = m < k ? m : k;
            memcpy(s->pe_first + s->pe_first_n, p, m);
            s->pe_first_n = (uint8_t)(s->pe_first_n + m);
        }
        s->pe_left -= k;
        p += k;
        n -= k;
        if (s->pe_count == 1 && s->pe_left == 0) {
            /* 80 81 82 83: the number is among the first, written as printed,
             * and the metadata has it with the digits of a byte swapped. */
            const uint8_t *q = s->pe_first;
            eu_tlv_t       x;
            bool           same = false;
            while (eu_tlv_next(&q, s->pe_first + s->pe_first_n, &x) == 1) {
                if (x.tag == 0x83 && x.len == 10) {
                    same = true;
                    for (int i = 0; i < 10; i++) {
                        same = same && x.v[i] == (uint8_t)(s->iccid[i] << 4 |
                                                           s->iccid[i] >> 4);
                    }
                    break;
                }
            }
            if (!same) {
                return R_MISMATCH;
            }
        }
    }
    return 0;
}

static uint32_t package_done(eu_card_t *c)
{
    eu_session_t *s = &c->s;
    prof_head_t   h;
    char          name[12];
    eu_tlv_t      m, x;

    if (s->pe_left != 0 || s->pe_have != 0 || s->pe_tag != 0xAA) {
        return R_ELEMENTS;
    }
    memset(&h, 0, sizeof(h));
    h.magic = MAGIC_PROF;
    memcpy(h.iccid, s->iccid, 10);
    h.cls = 2;
    if (eu_tlv_only(c->rsp, s->meta, 0xBF25, &m) &&
        eu_tlv_find(m.v, m.len, 0x95, &x) && x.len == 1) {
        h.cls = x.v[0];
    }
    h.size = s->size;
    h.size_crc = s->crc;
    h.meta = s->meta;
    h.crc = crc32(crc32(0, &h, sizeof(h)), c->rsp, s->meta);

    memset(c->k.nick[s->slot], 0, sizeof(c->k.nick[0]));
    file_name(name, F_PROF + s->slot);
    if (!c->st->write(c->st->ctx, name, 0, &h, sizeof(h)) ||
        !c->st->write(c->st->ctx, name, sizeof(h), c->rsp, s->meta)) {
        drop(c, 'P', s->slot, ".DAT");
        return R_MEMORY;
    }
    eu_profile_t *p = &c->prof[s->slot];
    p->used = true;
    p->cls = h.cls;
    p->meta = (uint16_t)s->meta;
    p->size = s->size;
    memcpy(p->iccid, s->iccid, 10);
    return 0;
}

/*
 * One segment: 87 configure or new keys, 88 metadata, 86 the package.
 * stage: 1 the channel is up, 2 configured, 3 metadata in, 4 new keys.
 */
static bool segment(eu_card_t *c, uint8_t *seg, uint32_t head, uint32_t len,
                    uint32_t tag)
{
    eu_session_t *s = &c->s;
    const uint32_t id = s->group == 0xA0   ? B_CONFIGURE
                        : s->group == 0xA1 ? B_METADATA
                        : s->group == 0xA2 ? B_KEYS
                                           : B_LOAD;
    const uint32_t want = s->group == 0xA1 ? 0x88 : s->group == 0xA3 ? 0x86 : 0x87;
    uint8_t *d;
    uint32_t n, e = 0;

    if (tag != want || len > 1024) {
        fail(c, id, R_STRUCTURE);
        return false;
    }
    if (!eu_bsp_open(&s->bsp, seg, head, len, tag != 0x88, &d, &n)) {
        fail(c, id, R_SECURITY);
        return false;
    }
    switch (s->group) {
    case 0xA0: {
        eu_tlv_t x;
        if (!eu_tlv_only(d, n, 0xBF24, &x)) {
            e = R_INPUT;
        }
        s->stage = 2;
        break;
    }
    case 0xA1:
        if (n > EU_RSP_MAX - s->meta) {
            e = R_INPUT;
            break;
        }
        memcpy(c->rsp + s->meta, d, n);
        s->meta += n;
        break;
    case 0xA2: {
        eu_tlv_t k, chain, enc, mac;
        if (!eu_tlv_only(d, n, 0xBF26, &k) ||
            !eu_tlv_find(k.v, k.len, 0x80, &chain) || chain.len != 16 ||
            !eu_tlv_find(k.v, k.len, 0x81, &enc) || enc.len != 16 ||
            !eu_tlv_find(k.v, k.len, 0x82, &mac) || mac.len != 16) {
            e = R_INPUT;
            break;
        }
        eu_bsp_keys(&s->bsp, enc.v, mac.v, chain.v);
        eu_wipe(d, n);
        s->stage = 4;
        break;
    }
    default: {
        char name[12];
        e = elements(c, d, n);
        if (e != 0) {
            break;
        }
        name_of(name, 'P', s->slot, ".UPP");
        if (!c->st->write(c->st->ctx, name, s->size, d, n)) {
            e = R_MEMORY;
            break;
        }
        s->crc = crc32(s->crc, d, n);
        s->size += n;
        c->changes++;
        break;
    }
    }
    if (e != 0) {
        fail(c, id, e);
        return false;
    }
    return true;
}

/* A group has all its segments. */
static bool group_done(eu_card_t *c)
{
    eu_session_t *s = &c->s;
    if (s->group == 0xA1) {
        const uint32_t e = metadata_done(c);
        if (e != 0) {
            fail(c, B_METADATA, e);
            return false;
        }
        s->stage = 3;
    } else if (s->group == 0xA3) {
        const uint32_t e = package_done(c);
        if (e != 0) {
            fail(c, B_LOAD, e);
            return false;
        }
        const int slot = s->slot;
        c->fault = 0;
        s->stage = 0; /* the package is not to be dropped any more */
        result(c, slot, 0, 0);
        notify(c, slot, EU_INSTALL);
        session_drop(c);
        (void)state_save(c);
        return false; /* there is an answer */
    }
    s->group = 0;
    return true;
}

static void f_load(eu_card_t *c)
{
    eu_session_t *s = &c->s;
    uint8_t      *p = c->cmd, *end = c->cmd + c->cmd_n;

    if (s->state != EU_S_LOADING) {
        /* BF36 { BF23 ... }: the length is of the whole package, and only its
         * beginning is here. */
        uint32_t       tag = 0, len = 0;
        const int      h = eu_tlv_head(p, c->cmd_n, &tag, &len);
        const uint8_t *q = p + (h > 0 ? h : 0);
        eu_tlv_t       t;
        s->state = EU_S_LOADING;
        c->changes++;
        if (h <= 0 || eu_tlv_next(&q, end, &t) != 1 || t.tag != 0xBF23) {
            fail(c, B_CHANNEL, R_INPUT);
            return;
        }
        const uint32_t e = secure_channel(c, &t);
        if (e != 0) {
            fail(c, B_CHANNEL, e);
            return;
        }
        s->stage = 1;
        p = c->cmd + (q - c->cmd);
    }
    rsp_begin(c); /* metadata is gathered in rsp[] meanwhile */
    while (p < end) {
        uint32_t  tag, len;
        const int h = eu_tlv_head(p, (size_t)(end - p), &tag, &len);
        if (h <= 0) {
            fail(c, B_LOAD, R_STRUCTURE);
            return;
        }
        if (s->group == 0) {
            const bool fits = (tag == 0xA0 && s->stage == 1) ||
                              (tag == 0xA1 && s->stage == 2) ||
                              (tag == 0xA2 && s->stage == 3) ||
                              (tag == 0xA3 && s->stage >= 3);
            if (!fits || len == 0) {
                fail(c, s->stage < 2 ? B_CONFIGURE
                        : s->stage < 3 ? B_METADATA
                                       : B_LOAD,
                     R_STRUCTURE);
                return;
            }
            s->group = (uint8_t)tag;
            s->left = s->whole = len;
            p += h;
            continue;
        }
        const uint32_t all = (uint32_t)h + len;
        if (all > (uint32_t)(end - p) || all > s->left) {
            fail(c, B_LOAD, R_STRUCTURE);
            return;
        }
        if (!segment(c, p, (uint32_t)h, all, tag)) {
            return;
        }
        s->left -= all;
        p += all;
        if (s->left == 0 && !group_done(c)) {
            return;
        }
    }
}

/* ---- commands ----------------------------------------------------------- */

/* A whole ES10 command is in cmd[].  False: not one of them. */
static bool es10(eu_card_t *c)
{
    eu_tlv_t t;
    uint32_t tag, len;

    rsp_begin(c);
    if (eu_tlv_head(c->cmd, c->cmd_n, &tag, &len) <= 0) {
        return false;
    }
    if (tag == 0xBF36 || (tag >= 0x86 && tag <= 0x88) ||
        (tag >= 0xA0 && tag <= 0xA3)) {
        if (c->s.state != (tag == 0xBF36 ? EU_S_PREPARED : EU_S_LOADING)) {
            return false;
        }
        f_load(c);
        return true;
    }
    if (!eu_tlv_only(c->cmd, c->cmd_n, tag, &t)) {
        return false;
    }
    if (c->s.state == EU_S_LOADING) {
        session_drop(c); /* the package was left in the middle */
        c->changes++;
    }
    switch (tag) {
    case 0xBF20:
        w_info1(c);
        return rsp_end(c);
    case 0xBF22:
        w_info2(c);
        return rsp_end(c);
    case 0xBF2E:
        f_challenge(c);
        return c->rsp_len != 0;
    case 0xBF38:
        f_auth(c, &t);
        return true;
    case 0xBF21:
        f_prepare(c, &t);
        return true;
    case 0xBF41:
        f_cancel(c, &t);
        return true;
    case 0xBF28:
    case 0xBF2B:
        f_notes(c, &t);
        return true;
    case 0xBF30:
        f_note_sent(c, &t);
        return true;
    case 0xBF2D:
        f_profiles(c, &t);
        return true;
    case 0xBF31:
    case 0xBF32:
    case 0xBF33:
        f_state(c, &t);
        return true;
    case 0xBF34:
        f_reset_memory(c, &t);
        return true;
    case 0xBF29:
        f_nickname(c, &t);
        return true;
    case 0xBF3C:
        f_addresses(c);
        return true;
    case 0xBF3F:
        f_set_address(c, &t);
        return true;
    case 0xBF3E:
        eu_w_tlv(&c->w, 0x5A, c->eid, 16);
        eu_w_close(&c->w, 0xBF3E, 0);
        return rsp_end(c);
    case 0xBF43: /* the rules authorisation table: nobody is allowed any */
        eu_w_head(&c->w, 0xA0, 0);
        eu_w_close(&c->w, 0xBF43, 0);
        return rsp_end(c);
    default:
        return false;
    }
}

static uint32_t sw(uint8_t *out, uint32_t n, uint32_t code)
{
    out[n] = (uint8_t)(code >> 8);
    out[n + 1] = (uint8_t)code;
    return n + 2;
}

/* 9000, or how much more there is to fetch */
static uint32_t sw_more(eu_card_t *c, uint8_t *out, uint32_t n)
{
    const uint32_t left = c->rsp_len - c->rsp_pos;
    return sw(out, n, left == 0 ? 0x9000u
                                : 0x6100u | (left > 255 ? 0u : left));
}

static uint32_t cmd_select(eu_card_t *c, uint32_t ch, const uint8_t *in,
                           uint32_t lc, uint8_t *out)
{
    rsp_begin(c);
    if (in[2] != 0x04 || lc < 5 || lc > 16 ||
        memcmp(in + 5, ISD_R, lc) != 0) {
        return sw(out, 0, 0x6A82);
    }
    c->selected |= (uint8_t)(1u << ch);
    c->cmd_on = false;
    if ((in[3] & 0x0C) == 0x0C) {
        return sw(out, 0, 0x9000);
    }
    eu_w_tlv(&c->w, 0x84, ISD_R, 16);
    eu_w_tlv(&c->w, 0xA5, "\x9F\x65\x01\xFF", 4);
    const uint32_t m = eu_w_open(&c->w);
    eu_w_tlv(&c->w, 0x82, SVN, 3);
    eu_w_close(&c->w, 0xE0, m);
    eu_w_close(&c->w, 0x6F, 0);
    (void)rsp_end(c);
    return sw_more(c, out, 0);
}

static uint32_t cmd_channel(eu_card_t *c, uint32_t ch, const uint8_t *in,
                            uint8_t *out)
{
    if (in[2] == 0x80) { /* close */
        const uint32_t k = in[3] != 0 ? in[3] : ch;
        if (k == 0 || k > 3 || (c->open & (1u << k)) == 0) {
            return sw(out, 0, 0x6A86);
        }
        c->open &= (uint8_t)~(1u << k);
        c->selected &= (uint8_t)~(1u << k);
        return sw(out, 0, 0x9000);
    }
    if (in[2] != 0 || in[3] > 3) {
        return sw(out, 0, 0x6A86);
    }
    for (uint32_t k = in[3] != 0 ? in[3] : 1; k <= 3; k++) {
        if ((c->open & (1u << k)) == 0) {
            c->open |= (uint8_t)(1u << k);
            if (in[3] != 0) {
                return sw(out, 0, 0x9000);
            }
            out[0] = (uint8_t)k;
            return sw(out, 1, 0x9000);
        }
        if (in[3] != 0) {
            break;
        }
    }
    return sw(out, 0, 0x6A81);
}

static uint32_t cmd_store(eu_card_t *c, uint32_t ch, const uint8_t *in,
                          uint32_t lc, uint8_t *out)
{
    const bool last = (in[2] & 0x80) != 0;
    if ((in[2] & 0x7F) != 0x11) {
        return sw(out, 0, 0x6A86);
    }
    if (in[3] == 0) {
        c->cmd_on = true;
        c->cmd_ch = (uint8_t)ch;
        c->cmd_block = 0;
        c->cmd_n = 0;
    }
    if (!c->cmd_on || c->cmd_ch != ch || c->cmd_block != in[3]) {
        c->cmd_on = false;
        return sw(out, 0, 0x6A86);
    }
    if (lc > EU_CMD_MAX - c->cmd_n) {
        c->cmd_on = false;
        return sw(out, 0, 0x6A84);
    }
    memcpy(c->cmd + c->cmd_n, in + 5, lc);
    c->cmd_n += lc;
    c->cmd_block++;
    if (!last) {
        return sw(out, 0, 0x9000);
    }
    c->cmd_on = false;
    if (!es10(c)) {
        rsp_begin(c);
        return sw(out, 0, 0x6A80);
    }
    return sw_more(c, out, 0);
}

uint32_t eu_card_apdu(eu_card_t *c, const uint8_t *in, uint32_t n,
                      uint8_t *out)
{
    if (n < 4) {
        return sw(out, 0, 0x6700);
    }
    const uint8_t cla = in[0], ins = in[1];
    if ((cla & 0x40) != 0 || cla == 0xFF) {
        return sw(out, 0, 0x6881);
    }
    if ((cla & 0x1C) != 0) {
        return sw(out, 0, 0x6E00);
    }
    const uint32_t ch = cla & 3u;
    if ((c->open & (1u << ch)) == 0) {
        return sw(out, 0, 0x6881);
    }
    const uint32_t lc = n > 5 ? in[4] : 0;
    if (n > 5 && n != 5 + lc && n != 6 + lc) {
        return sw(out, 0, 0x6700);
    }

    switch (ins) {
    case 0xA4:
        return cmd_select(c, ch, in, lc, out);
    case 0x70:
        return cmd_channel(c, ch, in, out);
    case 0xC0: {
        uint32_t want = n >= 5 && in[4] != 0 ? in[4] : 256u;
        const uint32_t left = c->rsp_len - c->rsp_pos;
        if (left == 0) {
            return sw(out, 0, 0x6985);
        }
        want = want < left ? want : left;
        if (rsp_take(c, out, want) != want) {
            rsp_begin(c);
            return sw(out, 0, 0x6F00);
        }
        return sw_more(c, out, want);
    }
    case 0xAA: /* TERMINAL CAPABILITY */
        return sw(out, 0, 0x9000);
    case 0xE2:
        if ((c->selected & (1u << ch)) == 0) {
            return sw(out, 0, 0x6985);
        }
        return cmd_store(c, ch, in, lc, out);
    default:
        return sw(out, 0, 0x6D00);
    }
}

void eu_card_reset(eu_card_t *c)
{
    session_drop(c);
    rsp_begin(c);
    c->open = 1; /* the basic channel always is */
    c->selected = 0;
    c->cmd_on = false;
    c->cmd_n = 0;
    c->changes++;
}

/* ---- for a screen ------------------------------------------------------- */

void eu_card_text(eu_card_t *c, int slot, uint32_t tag, char *to, size_t cap)
{
    uint32_t off, end, t, len, h;
    to[0] = 0;
    if (!there(c, slot) || !meta_range(c, slot, &off, &end)) {
        return;
    }
    for (; (h = file_tlv(c, F_PROF + slot, off, end, &t, &len)) != 0;
         off += h + len) {
        if (t == tag) {
            const uint32_t n = len < cap - 1 ? len : (uint32_t)cap - 1;
            to[get(c, F_PROF + slot, off + h, to, n) ? n : 0] = 0;
            return;
        }
    }
}

bool eu_card_verify(eu_card_t *c, int slot)
{
    prof_head_t h;
    uint8_t     b[128];
    char        name[12];
    uint32_t    crc = 0;
    if (!there(c, slot) || !get(c, F_PROF + slot, 0, &h, sizeof(h))) {
        return false;
    }
    name_of(name, 'P', slot, ".UPP");
    for (uint32_t at = 0; at < h.size;) {
        const uint32_t k = h.size - at < sizeof(b) ? h.size - at : sizeof(b);
        if (c->st->read(c->st->ctx, name, at, b, k) != (int32_t)k) {
            return false;
        }
        crc = crc32(crc, b, k);
        at += k;
    }
    return crc == h.size_crc;
}

void eu_iccid_text(const uint8_t iccid[10], char to[21])
{
    int n = 0;
    for (int i = 0; i < 20; i++) {
        const uint8_t d =
            (i & 1) == 0 ? iccid[i / 2] & 15u : iccid[i / 2] >> 4;
        if (d > 9) {
            break;
        }
        to[n++] = (char)('0' + d);
    }
    to[n] = 0;
}
