/*
 * FASTPUT.AXE - the board's end of a fast file transfer over the console's cable.
 *
 *     fastput <file> <bytes> [baud]          (tools/boardput.py types this itself)
 *
 * `recv` takes hex, a line at a time, each echoed: 0.3 KB/s on the S3-CAM.  This
 * takes the cable away from the console (con->wire_*, ABI 0.82), raises its speed
 * and reads the bytes as they are: 166 KB in 2.7 s, 28 Dec 2026.
 *
 * Blocks of 1024 bytes (the last one shorter), each followed by its FNV-1a, low
 * byte first.  The answer is one letter: K - written, send the next; N - spoiled
 * or late, the same again; E - the disk would not take it, the end.  The file
 * grows under a name ending in ~ and takes its own only when it is whole.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#define AG_APP_ABI_MINOR 82u
#include <string.h>

#include <argon/argon.h>
#include <argon/libc.h>

AG_APP("FASTPUT", "1.0", "argon", 0);

#define BLOCK 1024u

static uint8_t s_b[BLOCK + 4u];

static uint32_t number(const char *p)
{
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10u + (uint32_t)(*p++ - '0');
    return v;
}
static int take(const ag_con_api_t *con, uint32_t n)
{
    for (uint32_t got = 0; got < n;) {
        const int32_t r = con->wire_read(s_b + got, n - got, 3000);
        if (r <= 0) return 0;
        got += (uint32_t)r;
    }
    return 1;
}

int ag_main(int argc, char **argv)
{
    const ag_con_api_t *con = ag_api()->con;
    char                    half[AG_PATH_MAX];
    if (argc < 3 || strlen(argv[1]) + 1u > sizeof half || argv[1][0] == 0) {
        ag_printf("fastput <file> <bytes> [baud] - run by tools/boardput.py\n");
        return 2;
    }
    const uint32_t size = number(argv[2]), baud = argc > 3 ? number(argv[3]) : 921600u;
    strcpy(half, argv[1]);
    half[strlen(half) - 1u] = '~';
    const ag_handle_t h = ag_open(half, AG_O_WRONLY | AG_O_CREATE | AG_O_TRUNC);
    if (h < 0) { ag_printf("fastput: cannot write there (%d)\n", (int)h); return 1; }
    ag_printf("fastput: ready\n");
    ag_delay(400); /* what is not drawn yet would not be sent afterwards */
    if (con->wire_open(baud) != AG_OK) { ag_printf("fastput: the cable is taken\n"); (void)ag_close(h); (void)ag_unlink(half); return 1; }
    uint32_t at = 0;
    int      bad = 0, ok = 1;
    while (at < size && bad < 8 && ok) {
        const uint32_t n = size - at > BLOCK ? BLOCK : size - at;
        char           say = 'N';
        if (take(con, n + 4u)) {
            uint32_t sum = 2166136261u, want;
            for (uint32_t i = 0; i < n; i++) sum = (sum ^ s_b[i]) * 16777619u;
            memcpy(&want, s_b + n, 4);
            if (want == sum) {
                ok = ag_write(h, s_b, n) == (int32_t)n;
                say = ok ? 'K' : 'E';
                at += ok ? n : 0u;
                bad = 0;
            }
        }
        if (say == 'N') { bad++; while (con->wire_read(s_b, sizeof s_b, 60) > 0) { } }
        (void)con->wire_write(&say, 1);
    }
    (void)con->wire_close();
    ok = ag_close(h) == AG_OK && ok && at == size;
    if (ok) { (void)ag_unlink(argv[1]); ok = ag_rename(half, argv[1]) == AG_OK; }
    if (!ok) (void)ag_unlink(half);
    ag_delay(300);
    ag_printf("fastput: %s %u\n", ok ? "whole" : "FAILED", (unsigned)at);
    return !ok;
}
