/*
 * ArgonOS port - see uac.h.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "uac.h"

#include <math.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32S3
#define UAC_VECTOR 1
#endif
#endif
#include <string.h>

enum { DT_INTERFACE = 4, DT_ENDPOINT = 5, DT_CS_INTERFACE = 0x24, DT_CS_ENDPOINT = 0x25 };
enum { CLASS_AUDIO = 1, SUB_CONTROL = 1, SUB_STREAMING = 2 };
enum { AC_INPUT = 2, AC_OUTPUT = 3, AC_MIXER = 4, AC_SELECTOR = 5, AC_FEATURE = 6, AC_PROCESSING = 7, AC_EXTENSION = 8 };
enum { AS_GENERAL = 1, AS_FORMAT = 2 };

static uint32_t u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t u24(const uint8_t *p) { return u16(p) | (uint32_t)p[2] << 16; }

/* the descriptor at `at`, or NULL at the end or where the lengths make no sense */
static const uint8_t *desc_at(const uint8_t *cfg, uint32_t len, uint32_t at)
{
    return (at + 2u <= len && cfg[at] >= 2u && at + cfg[at] <= len) ? cfg + at : NULL;
}

/* a unit or a terminal of the control interface by its number */
static const uint8_t *unit(const uint8_t *cfg, uint32_t len, uint8_t ac, uint8_t id)
{
    const uint8_t *d;
    bool           in = false;
    for (uint32_t at = 0; (d = desc_at(cfg, len, at)) != NULL; at += d[0]) {
        if (d[1] == DT_INTERFACE && d[0] >= 9u) {
            in = d[2] == ac && d[5] == CLASS_AUDIO && d[6] == SUB_CONTROL;
        } else if (in && d[1] == DT_CS_INTERFACE && d[0] >= 5u && d[2] >= AC_INPUT && d[2] <= AC_EXTENSION && d[3] == id) {
            return d;
        }
    }
    return NULL;
}

/* what feeds a unit: the first of its inputs, 0 for a terminal that is a source */
static uint8_t source_of(const uint8_t *u)
{
    switch (u[2]) {
    case AC_OUTPUT:     return u[0] >= 9u ? u[7] : 0;
    case AC_FEATURE:    return u[4];
    case AC_MIXER:
    case AC_SELECTOR:   return (u[0] >= 6u && u[4] > 0u) ? u[5] : 0;
    case AC_PROCESSING:
    case AC_EXTENSION:  return (u[0] >= 8u && u[6] > 0u) ? u[7] : 0;
    default:            return 0;
    }
}

/*
 * The volume of the speaker: back from every output that is not the USB cable
 * itself to the terminal our stream comes in by; the feature unit on that road.
 */
static void find_feature(const uint8_t *cfg, uint32_t len, uint8_t link, uac_out_t *o)
{
    const uint8_t *d;
    bool           in = false;
    for (uint32_t at = 0; (d = desc_at(cfg, len, at)) != NULL; at += d[0]) {
        if (d[1] == DT_INTERFACE && d[0] >= 9u) {
            in = d[2] == o->ac_itf && d[5] == CLASS_AUDIO && d[6] == SUB_CONTROL;
            continue;
        }
        if (!in || d[1] != DT_CS_INTERFACE || d[0] < 9u || d[2] != AC_OUTPUT || (u16(d + 4) >> 8) == 1u) {
            continue;
        }
        const uint8_t *fu = NULL, *u = d;
        uint8_t        id = 0;
        for (int hops = 0; hops < 8 && u != NULL; hops++) { /* a card may lie in a circle */
            if (u[2] == AC_FEATURE && fu == NULL && u[0] >= 7u) {
                fu = u;
            }
            if ((id = source_of(u)) == link || id == 0u) {
                break;
            }
            u = unit(cfg, len, o->ac_itf, id);
        }
        if (id != link || fu == NULL || fu[5] == 0u) {
            continue;
        }
        o->fu = fu[3];
        o->fu_mute = o->fu_vol = 0;
        for (uint32_t ch = 0; ch < 8u && 6u + ch * fu[5] < (uint32_t)fu[0] - 1u; ch++) {
            const uint8_t bits = fu[6u + ch * fu[5]];
            if (bits & 1u) { o->fu_mute |= (uint8_t)(1u << ch); }
            if (bits & 2u) { o->fu_vol |= (uint8_t)(1u << ch); }
        }
        return;
    }
}

/* better: two sides before one, then 16 bits, 24, 32 - the sound has only 16 */
static int score(const uac_out_t *o) { return (o->channels == 2u ? 10 : 0) + 5 - o->bytes; }

uac_found_t uac_find_out(const uint8_t *cfg, uint32_t len, uint16_t max_mps, uac_out_t *out)
{
    const uint8_t *d;
    uac_out_t      c;            /* the setting being read */
    bool           stream = false, pcm = false, last_ep = false;
    uint8_t        ac = 0, ac_seen = 0, link = 0, best_link = 0;
    int            best = -1;
    uac_found_t    found = UAC_NONE;

    memset(&c, 0, sizeof(c));
    memset(out, 0, sizeof(*out));
    for (uint32_t at = 0;; at += d[0]) {
        d = desc_at(cfg, len, at);
        if (d == NULL || (d[1] == DT_INTERFACE && d[0] >= 9u)) {
            /* the setting before this one is complete now */
            if (stream && pcm && c.ep != 0u && c.channels != 0u && score(&c) > best && uac_pick_rate(&c, 48000u) != 0u) {
                best = score(&c);
                *out = c;
                best_link = link;
                found = UAC_OK;
            }
            if (d == NULL) {
                break;
            }
            stream = pcm = last_ep = false;
            if (d[5] != CLASS_AUDIO) {
                continue;
            }
            if (d[7] >= 0x20u) { /* bInterfaceProtocol: the class's version */
                if (found == UAC_NONE) { found = UAC_CLASS2; }
                continue;
            }
            if (d[6] == SUB_CONTROL) { ac = d[2]; ac_seen = 1; }
            if (d[6] == SUB_STREAMING && d[3] != 0u) {
                memset(&c, 0, sizeof(c));
                stream = true;
                c.ac_itf = ac; c.itf = d[2]; c.alt = d[3];
            }
            continue;
        }
        if (!stream) {
            continue;
        }
        if (d[1] == DT_CS_INTERFACE && d[0] >= 7u && d[2] == AS_GENERAL) {
            link = d[3];
            pcm = u16(d + 5) == 1u;
        } else if (d[1] == DT_CS_INTERFACE && d[0] >= 8u && d[2] == AS_FORMAT && d[3] == 1u) {
            if (d[4] >= 1u && d[4] <= 2u && d[5] >= 2u && d[5] <= 4u) {
                c.channels = d[4]; c.bytes = d[5];
            }
            if (d[7] == 0u && d[0] >= 14u) {
                c.rate_lo = u24(d + 8); c.rate_hi = u24(d + 11);
            } else {
                for (uint32_t i = 0; i < d[7] && c.rates < UAC_RATES && 11u + 3u * i <= d[0]; i++) {
                    c.rate[c.rates++] = u24(d + 8u + 3u * i);
                }
            }
        } else if (d[1] == DT_ENDPOINT && d[0] >= 7u && (d[3] & 3u) == 1u) {
            last_ep = false;
            if (d[2] & 0x80u) { /* the only thing a playing setting sends back is its clock */
                c.fb_ep = d[2];
                c.fb_mps = (uint8_t)(u16(d + 4) & 0x3Fu);
            } else if ((u16(d + 4) & 0x7FFu) <= max_mps) {
                c.ep = d[2];
                c.mps = (uint16_t)(u16(d + 4) & 0x7FFu);
                c.interval = d[6];
                last_ep = true;
            }
        } else if (d[1] == DT_CS_ENDPOINT && d[0] >= 4u && d[2] == 1u && last_ep) {
            c.rate_ctl = (d[3] & 1u) != 0u;
        }
    }
    if (found == UAC_OK && ac_seen) {
        find_feature(cfg, len, best_link, out);
    }
    return found;
}

static bool fits(const uac_out_t *o, uint32_t rate)
{
    return rate >= 8000u && rate <= 96000u && (rate + 999u) / 1000u * o->channels * o->bytes <= o->mps;
}

/*
 * The same rate if there is one; else the lowest that is a whole number of
 * times higher; else the lowest above it; else the highest there is.
 */
uint32_t uac_pick_rate(const uac_out_t *o, uint32_t want)
{
    static const uint32_t usual[] = { 48000u, 44100u, 32000u, 22050u, 16000u, 11025u, 8000u };
    uint32_t best = 0;
    int      how = 0;
    const uint32_t n = o->rates ? o->rates : (uint32_t)(sizeof(usual) / sizeof(usual[0]));
    if (want == 0u) {
        want = 48000u;
    }
    if (o->rates == 0u && want >= o->rate_lo && want <= o->rate_hi && fits(o, want)) {
        return want;
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t r = o->rates ? o->rate[i] : usual[i];
        if (!fits(o, r) || (o->rates == 0u && (r < o->rate_lo || r > o->rate_hi))) {
            continue;
        }
        const int k = r == want ? 4 : (r > want && r % want == 0u) ? 3 : r > want ? 2 : 1;
        if (k > how || (k == how && (k == 1 ? r > best : r < best))) {
            how = k; best = r;
        }
    }
    return best;
}

/* ---- the rate changer ---------------------------------------------------- */

static uint32_t gcd(uint32_t a, uint32_t b)
{
    while (b != 0u) { const uint32_t t = a % b; a = b; b = t; }
    return a;
}
static uint32_t phases_of(uint32_t in, uint32_t out)
{
    const uint32_t n = out / gcd(in, out);
    return n < UAC_PHASES_MAX ? n : UAC_PHASES_MAX; /* an odd ratio lands on the nearest place */
}
uint32_t uac_src_need(uint32_t in, uint32_t out) { return phases_of(in, out) * UAC_TAPS; }

static float bessel0(float x)
{
    float s = 1, t = 1;
    for (int k = 1; k < 20; k++) { t *= x * x / (4.0f * (float)k * (float)k); s += t; }
    return s;
}

/* The sum of 32 products, coefficients at a multiple of 16 bytes. */
static int32_t dot(const int16_t *h, const int16_t *a)
{
    int32_t x = 0;
    for (int k = 0; k < UAC_TAPS; k += 4) {
        x += h[k] * a[k] + h[k + 1] * a[k + 1] + h[k + 2] * a[k + 2] + h[k + 3] * a[k + 3];
    }
    return x;
}
#ifdef UAC_VECTOR
/* Eight at a time.  In C this took a synthesizer's 11.6 ms turn 1.5 of them. */
static inline int32_t dot8(const int16_t *h, const int16_t *a)
{
    int32_t x, sh = 0;
    __asm__ volatile("ee.zero.accx\n"
                     "ee.ld.128.usar.ip q1, %[a], 16\n"
                     "ee.ld.128.usar.ip q2, %[a], 16\n"
                     "ee.src.q q3, q1, q2\n"
                     "ee.vld.128.ip q0, %[h], 16\n"
                     "ee.vmulas.s16.accx q0, q3\n"
                     "ee.vld.128.ip q1, %[a], 16\n"
                     "ee.src.q q3, q2, q1\n"
                     "ee.vld.128.ip q0, %[h], 16\n"
                     "ee.vmulas.s16.accx q0, q3\n"
                     "ee.vld.128.ip q2, %[a], 16\n"
                     "ee.src.q q3, q1, q2\n"
                     "ee.vld.128.ip q0, %[h], 16\n"
                     "ee.vmulas.s16.accx q0, q3\n"
                     "ee.vld.128.ip q1, %[a], 16\n"
                     "ee.src.q q3, q2, q1\n"
                     "ee.vld.128.ip q0, %[h], 16\n"
                     "ee.vmulas.s16.accx q0, q3\n"
                     "ee.srs.accx %[x], %[sh], 0\n"
                     : [x] "=&a"(x), [a] "+&a"(a), [h] "+&a"(h)
                     : [sh] "a"(sh)
                     : "memory");
    return x;
}
#else
#define dot8 dot
#endif

void uac_src_init(uac_src_t *s, uint32_t in, uint32_t out, int16_t *h)
{
    const uint32_t g = gcd(in, out);
    /* where the filter is halfway down, in turns of an input sample: as near the
     * top of the slower side as 32 points let it be */
    const float pi = 3.14159265f, beta = 7.0f, half = (float)UAC_TAPS / 2, cut = (out < in ? (float)out / (float)in : 1.0f) * .455f;
    memset(s, 0, sizeof(*s));
    s->in = in / g; s->out = out / g; s->phases = phases_of(in, out); s->h = h;
    for (uint32_t p = 0; p < s->phases; p++) {
        float w[UAC_TAPS], sum = 0;
        for (int k = 0; k < UAC_TAPS; k++) {
            /* tap 0 is the oldest sample; the output lies between taps 15 and 16 */
            const float x = (float)k - (half - 1) - (float)p / (float)s->phases, e = x / half;
            const float v = x == 0.0f ? 2 * cut : sinf(2 * pi * cut * x) / (pi * x);
            w[k] = e * e < 1 ? v * bessel0(beta * sqrtf(1 - e * e)) : 0;
            sum += w[k];
        }
        /* half of the scale, so that the sum of 32 cannot run over; and exactly
         * that much in every place, or the places differ in loudness and hum */
        int32_t left = 16384, top = 0;
        int16_t *q = h + p * UAC_TAPS;
        for (int k = 0; k < UAC_TAPS; k++) {
            q[k] = (int16_t)lrintf(w[k] / sum * 16384.0f);
            left -= q[k];
            top = q[k] > q[top] ? k : top;
        }
        q[top] = (int16_t)(q[top] + left);
    }
#ifdef UAC_VECTOR
    /* asked, not believed: every place a sample can lie at, against the C */
    s->fast = ((uintptr_t)h & 15u) == 0u;
    for (uint32_t i = 0; i < UAC_TAPS * 2u; i++) { s->z[0][i] = (int16_t)(i * 7919u * 13u); }
    for (uint32_t i = 0; i < UAC_TAPS && s->fast; i++) {
        const int16_t *q = h + i % s->phases * UAC_TAPS;
        s->fast = dot8(q, s->z[0] + i) == dot(q, s->z[0] + i);
    }
    memset(s->z, 0, sizeof(s->z));
#endif
}

static int16_t clip(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

void uac_src_slow(uac_src_t *s, uint32_t ppm)
{
    s->slow = s->out < 100u ? 0u : (uint32_t)((uint64_t)s->in * (ppm < 4000u ? ppm : 4000u) * 65536u / 1000000u);
}

uint32_t uac_src_run(uac_src_t *s, const int16_t *in, uint32_t *n_in, uint32_t in_channels, int16_t *out, uint32_t max_out)
{
    uint32_t took = 0, made = 0;
    for (;;) {
        while (s->at >= s->out) { /* the output has walked past this sample */
            if (took == *n_in) {
                return made;
            }
            const int16_t l = in[took * in_channels], r = in[took * in_channels + in_channels - 1u];
            s->z[0][s->zi] = s->z[0][s->zi + UAC_TAPS] = l;
            s->z[1][s->zi] = s->z[1][s->zi + UAC_TAPS] = r;
            s->zi = (s->zi + 1u) % UAC_TAPS;
            s->at -= s->out;
            took++;
        }
        if (made == max_out) {
            *n_in = took;
            return made;
        }
        const int16_t *h = s->h + (s->phases == s->out ? s->at : (uint32_t)((uint64_t)s->at * s->phases / s->out)) * UAC_TAPS;
        const int16_t *a = s->z[0] + s->zi, *b = s->z[1] + s->zi;
        const int32_t  x = (1 << 13) + (s->fast ? dot8(h, a) : dot(h, a)), y = (1 << 13) + (s->fast ? dot8(h, b) : dot(h, b));
        out[made * 2u] = clip(x >> 14);
        out[made * 2u + 1u] = clip(y >> 14);
        made++;
        s->at += s->in;
        s->slow_at += s->slow;
        s->at -= s->slow_at >> 16;
        s->slow_at &= 0xFFFFu;
    }
}
