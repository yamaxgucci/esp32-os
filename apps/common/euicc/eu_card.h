/*
 * eUICC - a consumer eSIM card (GSMA SGP.22) in software: ISD-R, the ES10a,
 * ES10b and ES10c functions, the download of a bound profile package.
 *
 * WHAT IT IS FOR.  Trying an LPA or an SM-DP+ without buying a card.  It holds
 * the open test certificates of SGP.26 and is told by its owner which test root
 * to accept (`pin`): an identity under any other root is refused, so it cannot
 * be made to speak for a card on a real operator's server - and no such server
 * would accept it.
 *
 * WHAT IT IS NOT.  A SIM.  A downloaded profile is checked, deciphered and
 * kept, its header and its end are read, and nothing in it is run: there is no
 * file system, no USIM and no authentication to a network.
 *
 * MEMORY.  One eu_card_t, under 7 KB, and nothing else: a profile goes to the
 * store segment by segment, and an answer is made of pieces of files that are
 * read when the terminal asks for them.  About 2 KB of stack.
 *
 * No operating system here: files come through eu_store_t, random bytes through
 * eu_random_source.  The host tests build the same sources.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#ifndef EU_CARD_H
#define EU_CARD_H

#include "eu_crypto.h"
#include "eu_tlv.h"

#define EU_PROFILES 8
#define EU_NOTES 16
#define EU_NICK 64
#define EU_ADDR 128
#define EU_CMD_MAX 2048  /* one ES10 command, put together from its blocks */
#define EU_RSP_MAX 1536  /* what of an answer is not in a file; metadata */
#define EU_SEGS 48
#define EU_APDU_MAX 261
#define EU_REPLY_MAX 258 /* 256 bytes and the status word */

/* Files by name, all small.  Names are 8.3 and have no directory. */
typedef struct {
    void *ctx;
    /* bytes read, or negative */
    int32_t (*read)(void *ctx, const char *name, uint32_t off, void *buf,
                    uint32_t n);
    /* off 0 makes the file anew, any other is its end */
    bool (*write)(void *ctx, const char *name, uint32_t off, const void *buf,
                  uint32_t n);
    int32_t (*size)(void *ctx, const char *name); /* negative: no such file */
    void (*remove)(void *ctx, const char *name);
    uint32_t (*room)(void *ctx); /* free bytes */
} eu_store_t;

enum {
    EU_OK = 0,
    EU_NO_IDENT,  /* there is no IDENT.DAT */
    EU_BAD_IDENT, /* it does not hold together: a signature, a role, the key */
    EU_NOT_TEST,  /* its root is not the one this card is for */
    EU_NO_RANDOM,
};

/* What a change of a profile's state answers, the numbers of ES10c. */
enum {
    EU_ST_OK = 0,
    EU_ST_NOT_FOUND = 1,
    EU_ST_WRONG_STATE = 2,
    EU_ST_POLICY = 3,
    EU_ST_ERROR = 127,
};

enum { EU_INSTALL = 0x80, EU_ENABLE = 0x40, EU_DISABLE = 0x20, EU_DELETE = 0x10 };

typedef struct {
    bool     used;
    uint8_t  cls; /* 0 test, 1 provisioning, 2 operational */
    uint8_t  iccid[10];
    uint16_t meta; /* bytes of metadata */
    uint32_t size; /* bytes of the package */
} eu_profile_t;

typedef struct {
    bool     used, pir;
    uint8_t  event;
    uint16_t meta_off, meta_len, size;
    uint32_t seq;
} eu_note_t;

typedef struct {
    uint32_t off;
    uint16_t len;
    uint8_t  file; /* 0: rsp[] */
} eu_seg_t;

typedef struct {
    uint32_t magic, gen, seq;
    uint8_t  enabled, pad[3];
    char     dp[EU_ADDR];
    char     nick[EU_PROFILES][EU_NICK + 1];
    uint32_t crc;
} eu_state_t;

enum { EU_S_NONE, EU_S_CHALLENGE, EU_S_AUTH, EU_S_PREPARED, EU_S_LOADING };

typedef struct {
    uint8_t  state;
    uint8_t  challenge[16];
    uint8_t  tid[16], tid_len;
    char     addr[EU_ADDR];
    uint8_t  addr_len;
    uint8_t  oid[32], oid_len;
    uint8_t  sig1[64];           /* euiccSignature1 */
    uint8_t  dp_pub[64];         /* CERT.DPpb */
    uint8_t  ot_priv[32], ot_pub[64];
    eu_bsp_t bsp;
    /* the package on its way in */
    uint8_t  group, stage, slot;
    uint32_t left, whole;        /* of the group */
    uint32_t meta, size, crc;
    uint8_t  iccid[10];
    bool     have_iccid;
    /* the profile elements, as they go by */
    uint8_t  pe_head[8], pe_have;
    uint32_t pe_left, pe_count, pe_tag;
    uint8_t  pe_first[96], pe_first_n;
    bool     pe_checked;
} eu_session_t;

typedef struct {
    const eu_store_t *st;
    /* identity */
    uint8_t  eid[16], ci_ski[20], ci_pub[64], priv[32];
    uint16_t eum_off, eum_len, cert_off, cert_len;
    /* what is kept */
    eu_state_t   k;
    eu_profile_t prof[EU_PROFILES];
    eu_note_t    note[EU_NOTES];
    uint32_t     changes; /* goes up when what is kept is not what it was; a
                           * download under way shows in s.state and s.left */
    int          fault;   /* why the last download failed: command << 8 | reason */
    /* the terminal */
    uint8_t      open, selected; /* a bit for each of the four channels */
    uint8_t      cmd_ch, cmd_block;
    bool         cmd_on;
    uint32_t     cmd_n;
    eu_session_t s;
    /* the answer */
    eu_w_t   w;
    uint32_t ram_done, rsp_pos, rsp_len;
    uint32_t nseg;
    eu_seg_t seg[EU_SEGS];
    uint8_t  cmd[EU_CMD_MAX];
    uint8_t  rsp[EU_RSP_MAX];
} eu_card_t;

/* `pin` is the subject key identifier of the only root to accept. */
int eu_card_init(eu_card_t *c, const eu_store_t *st, const uint8_t pin[20]);

/* The RST line: channels closed, a download under way forgotten. */
void eu_card_reset(eu_card_t *c);

/* One command APDU in, `out` (EU_REPLY_MAX) filled, its length returned. */
uint32_t eu_card_apdu(eu_card_t *c, const uint8_t *in, uint32_t n,
                      uint8_t *out);

/* What the screen does; the same as ES10c, notifications included. */
int  eu_card_enable(eu_card_t *c, int slot);
int  eu_card_disable(eu_card_t *c, int slot);
int  eu_card_delete(eu_card_t *c, int slot);
static inline int eu_card_enabled(const eu_card_t *c)
{
    return c->k.enabled < EU_PROFILES ? c->k.enabled : -1;
}

/* A text of the metadata: 0x91 the provider, 0x92 the name.  UTF-8. */
void eu_card_text(eu_card_t *c, int slot, uint32_t tag, char *to, size_t cap);
/* Is the stored package still what was downloaded? */
bool eu_card_verify(eu_card_t *c, int slot);
void eu_iccid_text(const uint8_t iccid[10], char to[21]);

#endif /* EU_CARD_H */
