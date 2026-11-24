/*
 * ArgonOS - a test card drawn straight into the glass (gfx->glass, ABI 0.81).
 *
 *   glasscard [seconds]     held that long (default 600), then the console
 *                           comes back
 *   glasscard erase [s]     the same, erasing Fallout's art store (artfs)
 *                           64 KB at a time meanwhile, as a map load does -
 *                           the cache is off for each one, and whether the
 *                           glass keeps still through that is the question
 *                           (the store is emptied at every map anyway)
 *
 * For a panel the chip scans out itself, where the question is not "did the
 * pixels arrive" but "did they arrive in the right PLACE" - and the only
 * instrument is somebody looking.  So every edge says which edge it is, in
 * colours, ten pixels each, and somebody looking can name the offset exactly:
 *
 *   left edge,  outward in:  red, green, blue, yellow   (x 0..39)
 *   right edge, inward:      cyan, magenta, white, orange (x 600..639)
 *   top rows y 0..9 grey, bottom rows y 470..479 grey
 *
 * A picture shifted by n rows of the glass shows the first colours at the far
 * edge, n pixels of them.  Between the edges:
 *
 *   upper half   a one-pixel checkerboard and one-pixel lines both ways -
 *                the finest detail a panel can be asked for, where a pixel
 *                clock sampled on the wrong edge or a panel flickering at a
 *                low refresh shows first
 *   lower half   a grey ramp, 32 steps, where inversion flicker shows
 *
 * Built like any other application:
 *
 *   python tools/mkaxe.py --arch xtensa --gcc xtensa-esp32s3-elf-gcc \
 *       --include sdk/include -o build/apps/GLASSCRD.AXE apps/glasscard/glasscard.c
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <argon/argon.h>

AG_APP("GLASSCRD", "1.0", "argon", 0);

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

static const uint16_t k_left[4] = {
    RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255), RGB(255, 255, 0),
};
static const uint16_t k_right[4] = {
    RGB(0, 255, 255), RGB(255, 0, 255), RGB(255, 255, 255), RGB(255, 128, 0),
};

static uint16_t card(int x, int y, int pw, int ph)
{
    if (x < 40) {
        return k_left[x / 10];
    }
    if (x >= pw - 40) {
        return k_right[(x - (pw - 40)) / 10];
    }
    if (y < 10 || y >= ph - 10) {
        return RGB(128, 128, 128);
    }
    if (y < ph / 2) {
        const int third = (pw - 80) / 3;
        const int xi = x - 40;
        if (xi < third) {
            return ((x ^ y) & 1) ? RGB(255, 255, 255) : 0; /* checkerboard */
        }
        if (xi < 2 * third) {
            return (x & 1) ? RGB(255, 255, 255) : 0; /* vertical lines */
        }
        return (y & 1) ? RGB(255, 255, 255) : 0; /* horizontal lines */
    }
    const int v = ((x - 40) * 32 / (pw - 80)) * 8;
    return RGB(v, v, v);
}

static void draw(uint16_t *g, const ag_glass_t *gl, int pw, int ph)
{
    const int gw = gl->glass_w;
    for (int y = 0; y < ph; y++) {
        for (int x = 0; x < pw; x++) {
            const uint16_t c = card(x, y, pw, ph);
            if (gl->turn) {
                g[(size_t)x * gw + (gw - 1 - y)] = c;
            } else {
                g[(size_t)y * gw + x] = c;
            }
        }
    }
}

int ag_main(int argc, char **argv)
{
    uint32_t secs = 600;
    int      a = 1;
    bool     erase = false;
    if (argc > a && argv[a][0] == 'e') {
        erase = true;
        a++;
    }
    if (argc > a) {
        secs = 0;
        for (const char *p = argv[a]; *p >= '0' && *p <= '9'; p++) {
            secs = secs * 10 + (uint32_t)(*p - '0');
        }
    }

    ag_gfxinfo_t info;
    if (ag_gfx_acquire(&info) != AG_OK) {
        ag_print("glasscard: cannot take the display\n");
        return 1;
    }
    ag_glass_t gl;
    if (!AG_HAS(g_ag_api->gfx, glass) || g_ag_api->gfx->glass(&gl) != AG_OK) {
        ag_print("glasscard: this display has no glass of its own\n");
        ag_gfx_release();
        return 1;
    }
    const int pw = gl.turn ? gl.glass_h : gl.glass_w;
    const int ph = gl.turn ? gl.glass_w : gl.glass_h;

    /* Both buffers, so whichever is on show is the card. */
    for (int i = 0; i < 2; i++) {
        const int32_t b = g_ag_api->gfx->glass_back();
        if (b < 0) {
            break;
        }
        draw((uint16_t *)gl.buf[b], &gl, pw, ph);
        g_ag_api->gfx->glass_show();
    }
    ag_printf("glasscard: %dx%d picture on a %ux%u glass%s, held %u s\n", pw, ph,
              (unsigned)gl.glass_w, (unsigned)gl.glass_h,
              gl.turn ? " turned a quarter" : "", (unsigned)secs);

    const ag_store_api_t *st = ag_api()->store;
    ag_store_t store = (erase && st != NULL) ? st->open("artfs") : NULL;
    if (erase && store == NULL) {
        ag_print("glasscard: no artfs store to erase\n");
    }
    const uint64_t store_bytes = store != NULL ? st->bytes(store) : 0;
    uint64_t at = 0;
    uint32_t erases = 0, worst_ms = 0;
    const uint32_t until = ag_millis() + secs * 1000u;
    while ((int32_t)(ag_millis() - until) < 0) {
        if (store != NULL && store_bytes >= 65536u) {
            if (at + 65536u > store_bytes) {
                at = 0;
            }
            const uint32_t t0 = ag_millis();
            (void)st->erase(store, at, 65536u);
            const uint32_t dt = ag_millis() - t0;
            worst_ms = dt > worst_ms ? dt : worst_ms;
            at += 65536u;
            if (++erases % 20u == 0u) {
                ag_printf("glasscard: %u erases of 64 KB, worst %u ms\n",
                          (unsigned)erases, (unsigned)worst_ms);
            }
        }
        ag_delay(200);
    }
    ag_gfx_release();
    return 0;
}
