/*
 * QUILT's engine - WAV files, read a piece at a time as 16 bits.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "dw.h"
#include <string.h>

static uint32_t u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t u16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }

int dw_wav_open(dw_wav *w, const dw_src *f)
{
    uint8_t h[40];
    memset(w, 0, sizeof *w);
    if (f->read(f->arg, 0, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return 0;
    uint32_t at = 12, align = 0;
    for (int i = 0; i < 64; i++) {
        if (f->read(f->arg, at, h, 8) != 8) return 0;
        const uint32_t n = u32(h + 4);
        if (!memcmp(h, "fmt ", 4) && n >= 16) {
            const int32_t k = n < sizeof h ? (int32_t)n : (int32_t)sizeof h;
            if (f->read(f->arg, at + 8, h, k) != k) return 0;
            uint32_t tag = u16(h);
            if (tag == 0xFFFE && k >= 26) tag = u16(h + 24);
            w->ch = (uint8_t)u16(h + 2); w->rate = u32(h + 4); align = u16(h + 12); w->bits = (uint8_t)u16(h + 14);
            w->flt = tag == 3;
            if ((tag != 1 && tag != 3) || w->ch < 1 || w->ch > 8 || w->rate < 4000 || w->rate > 192000 || (w->flt ? w->bits != 32 : w->bits != 8 && w->bits != 16 && w->bits != 24 && w->bits != 32) || align != (uint32_t)w->ch * w->bits / 8) return 0;
        } else if (!memcmp(h, "data", 4)) {
            if (!align) return 0;
            uint32_t bytes = n;
            w->at = at + 8;
            if (bytes > 0xFFFFFFF0u - w->at) bytes = 0xFFFFFFF0u - w->at;
            /* a recording that was cut off, or one still being written, says too much or nothing */
            uint8_t  b;
            if (bytes == 0 || f->read(f->arg, w->at + bytes - 1, &b, 1) != 1) {
                uint32_t lo = 0, hi = bytes ? bytes : 0x40000000u;
                while (hi - lo > align) { const uint32_t m = lo + (hi - lo) / 2; if (f->read(f->arg, w->at + m, &b, 1) == 1) lo = m; else hi = m; }
                bytes = lo;
            }
            w->frames = bytes / align;
            w->ok = w->frames > 0;
            return w->ok;
        }
        if (n > 0xFFFFFFF0u - at - 9) return 0;
        at += 8 + n + (n & 1);
    }
    return 0;
}

int32_t dw_wav_read(const dw_wav *w, const dw_src *f, uint32_t from, int16_t *to, int32_t n, int sides, uint8_t *tmp, int32_t tmpn)
{
    const int32_t b = w->bits / 8, al = b * w->ch, room = tmpn / al;
    int32_t       got = 0;
    if (from >= w->frames) return 0;
    if ((uint32_t)n > w->frames - from) n = (int32_t)(w->frames - from);
    while (got < n) {
        const int32_t k = n - got < room ? n - got : room, r = f->read(f->arg, w->at + (from + (uint32_t)got) * (uint32_t)al, tmp, k * al) / al;
        if (r <= 0) break;
        for (int32_t i = 0; i < r; i++) {
            int32_t s[2];
            for (int c = 0; c < 2; c++) {
                const uint8_t *p = tmp + i * al + (c < w->ch ? c : 0) * b;
                if (w->flt) {
                    union { uint32_t u; float f; } x = { u32(p) };
                    s[c] = x.f >= 1 ? 32767 : x.f <= -1 ? -32768 : x.f == x.f ? (int32_t)(x.f * 32767) : 0;
                } else s[c] = b == 1 ? ((int32_t)p[0] - 128) * 256 : b == 2 ? (int16_t)u16(p) : b == 3 ? (int16_t)u16(p + 1) : (int16_t)u16(p + 2);
            }
            if (sides == 2) { *to++ = (int16_t)s[0]; *to++ = (int16_t)s[1]; }
            else *to++ = (int16_t)(w->ch > 1 ? (s[0] + s[1]) / 2 : s[0]);
        }
        got += r;
        if (r < k) break;
    }
    return got;
}
void dw_wav_head(uint8_t h[44], uint32_t frames, uint32_t rate, int ch)
{
    const uint32_t n = frames * (uint32_t)ch * 2, v[] = { 36 + n, 16, 1 | (uint32_t)ch << 16, rate, rate * (uint32_t)ch * 2, (uint32_t)ch * 2 | 16u << 16, n };
    static const uint8_t at[] = { 4, 16, 20, 24, 28, 32, 40 };
    memcpy(h, "RIFF....WAVEfmt ", 16); memcpy(h + 36, "data", 4);
    for (int i = 0; i < 7; i++) for (int k = 0; k < 4; k++) h[at[i] + k] = (uint8_t)(v[i] >> 8 * k);
}
