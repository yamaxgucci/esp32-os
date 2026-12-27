/*
 * ArgonOS - the test eUICC of apps/common/euicc as a program for the PC: the
 * same sources as in ESIM.AXE, its files in a directory, frames of eu_wire on
 * stdin and stdout.  For trying the card with an LPA without a board:
 *
 *   python tools/esim/bridge.py --exec build-host/eucard DIR -- profile list
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "eu_card.h"
#include "eu_test_root.h"
#include "eu_wire.h"

static FILE *at(void *dir, const char *name, const char *how)
{
    char p[600];
    snprintf(p, sizeof(p), "%s/%s", (const char *)dir, name);
    return fopen(p, how);
}

static int32_t f_size(void *d, const char *name)
{
    FILE *f = at(d, name, "rb");
    if (f == NULL) {
        return -1;
    }
    fseek(f, 0, SEEK_END);
    const int32_t n = (int32_t)ftell(f);
    fclose(f);
    return n;
}

static int32_t f_read(void *d, const char *name, uint32_t off, void *b,
                      uint32_t n)
{
    FILE *f = at(d, name, "rb");
    if (f == NULL) {
        return -1;
    }
    fseek(f, (long)off, SEEK_SET);
    const int32_t k = (int32_t)fread(b, 1, n, f);
    fclose(f);
    return k;
}

static bool f_write(void *d, const char *name, uint32_t off, const void *b,
                    uint32_t n)
{
    FILE *f = at(d, name, off == 0 ? "wb" : "ab");
    if (f == NULL) {
        return false;
    }
    const bool ok = fwrite(b, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static void f_remove(void *d, const char *name)
{
    char p[600];
    snprintf(p, sizeof(p), "%s/%s", (const char *)d, name);
    remove(p);
}

static uint32_t f_room(void *d)
{
    (void)d;
    return 1000000;
}

static bool fill(void *buf, size_t n)
{
#ifdef _WIN32
    unsigned v;
    for (size_t i = 0; i < n; i++) {
        if (rand_s(&v) != 0) {
            return false;
        }
        ((uint8_t *)buf)[i] = (uint8_t)v;
    }
    return true;
#else
    FILE      *f = fopen("/dev/urandom", "rb");
    const bool ok = f != NULL && fread(buf, 1, n, f) == n;
    if (f != NULL) {
        fclose(f);
    }
    return ok;
#endif
}

int main(int argc, char **argv)
{
    static eu_card_t card;
    static eu_wire_t rx;
    uint8_t          reply[EU_REPLY_MAX], frame[EU_WIRE_MAX];
    int              ch;

    if (argc != 2) {
        fprintf(stderr, "eucard DIR\n");
        return 2;
    }
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    const eu_store_t st = {argv[1], f_read, f_write, f_size, f_remove, f_room};
    eu_random_source(fill);
    const int state = eu_card_init(&card, &st, EU_TEST_ROOT);
    fprintf(stderr, "eucard: state %d, %u bytes\n", state,
            (unsigned)sizeof(card));
    while ((ch = getchar()) != EOF) {
        uint32_t len, n = 0;
        if (eu_wire_feed(&rx, (uint8_t)ch, &len) == 0) {
            continue;
        }
        const uint8_t type = rx.b[2];
        if (type == 'H') {
            reply[0] = EU_WIRE_VERSION;
            reply[1] = (uint8_t)state;
            memcpy(reply + 2, card.eid, 16);
            n = 18;
        } else if (type == 'R') {
            eu_card_reset(&card);
        } else if (type == 'A' && state == EU_OK) {
            n = eu_card_apdu(&card, rx.b + 6, len, reply);
        }
        const uint32_t k =
            eu_wire_frame(frame, (uint8_t)(type | 0x20), rx.b[3], reply, n);
        fwrite(frame, 1, k, stdout);
        fflush(stdout);
        if (type == 'Q') {
            break;
        }
    }
    return 0;
}
