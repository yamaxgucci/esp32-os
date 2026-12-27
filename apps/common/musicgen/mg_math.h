/*
 * MUSICGEN - the arithmetic an image without a libm has to bring along.
 *
 * Two families on purpose.  The composer decides things - which chord, which
 * hit is dropped - by comparing doubles, and it is checked note for note
 * against the browser version it was ported from, so its functions are double
 * and accurate to the last few bits.  The synthesizer only makes sound: its
 * functions are single precision (the core has a unit for that) and as short
 * as the ear allows.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef MG_MATH_H
#define MG_MATH_H

#include <stdint.h>

#define MG_PI 3.14159265358979323846

double mg_floor(double x);
double mg_round(double x); /* JavaScript's: halves go up, also below zero */
double mg_exp(double x);
double mg_pow(double a, double b);
double mg_sin(double x);
static inline double mg_abs(double x) { return x < 0 ? -x : x; }
static inline double mg_min(double a, double b) { return a < b ? a : b; }
static inline double mg_max(double a, double b) { return a > b ? a : b; }
static inline double mg_clamp(double x, double a, double b)
{
    return mg_max(a, mg_min(b, x));
}
static inline double mg_lerp(double a, double b, double t)
{
    return a + (b - a) * t;
}

/* ---- single precision, for sound --------------------------------------- */

static inline float mgf_abs(float x) { return x < 0.0f ? -x : x; }

/* The core divides in a library call and has no square root to speak of, but
 * it has a first guess for both; two steps of Newton make it a float. */
static inline float mgf_rcp(float x)
{
#ifdef __xtensa__
    float q;
    __asm__("recip0.s %0, %1" : "=f"(q) : "f"(x));
    q += q * (1.0f - x * q);
    q += q * (1.0f - x * q);
    return q;
#else
    return 1.0f / x;
#endif
}

/* 2^x, good to 2e-4 relative: a fraction of a cent. */
static inline float mgf_exp2(float x)
{
    union { float f; int32_t i; } u;
    if (x < -40.0f) return 0.0f;
    if (x > 30.0f) x = 30.0f;
    int32_t k = (int32_t)x;
    if (x < (float)k) k--;
    const float f = x - (float)k;
    u.f = 1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0554907f +
                 f * (0.0096779f + f * 0.0014578f))));
    u.i += k * (1 << 23);
    return u.f;
}
static inline float mgf_exp(float x) { return mgf_exp2(x * 1.4426950f); }

static inline float mgf_log2(float x)
{
    union { float f; int32_t i; } u;
    if (x < 1e-20f) return -66.0f;
    u.f = x;
    int32_t e = ((u.i >> 23) & 255) - 127;
    u.i = (u.i & 0x007fffff) | 0x3f800000;
    float m = u.f;
    if (m > 1.41421356f) { m *= 0.5f; e++; }
    const float s = (m - 1.0f) * mgf_rcp(m + 1.0f), q = s * s;
    return (float)e + s * (2.8853904f + q * (0.9617968f + q * 0.5770780f));
}
static inline float mgf_pow(float a, float b)
{
    return a <= 0.0f ? 0.0f : mgf_exp2(b * mgf_log2(a));
}
static inline float mgf_sqrt(float a)
{
#ifdef __xtensa__
    float q;
    if (a < 1e-12f) return 0.0f;
    __asm__("rsqrt0.s %0, %1" : "=f"(q) : "f"(a));
    q *= 1.5f - 0.5f * a * q * q;
    q *= 1.5f - 0.5f * a * q * q;
    return a * q;
#else
    return a < 1e-12f ? 0.0f : mgf_pow(a, 0.5f); /* nothing for next to nothing, as on the chip */
#endif
}
static inline float mgf_db(float d) { return mgf_exp2(d * 0.16609640f); }

/* sine of a phase in turns, 0..1; parabolas, within 0.1 % */
static inline float mgf_sn(float p)
{
    const float x = p < 0.5f ? p * 4.0f - 1.0f : 3.0f - p * 4.0f;
    const float y = p < 0.5f ? 1.0f - x * x : x * x - 1.0f;
    return y * (0.775f + 0.225f * mgf_abs(y));
}
static inline float mgf_frac(float p)
{
    const int32_t k = (int32_t)p;
    p -= (float)k;
    return p < 0.0f ? p + 1.0f : p;
}
/* any phase in turns */
static inline float mgf_sin1(float p) { return mgf_sn(mgf_frac(p)); }
static inline float mgf_tan(float x) /* |x| < 1.45 */
{
    const float q = x * x;
    return x * (1.0f - q * (0.1111111f - q * 0.0010582f)) *
           mgf_rcp(1.0f - q * (0.4444444f - q * (0.0158730f)));
}
static inline float mgf_tanh(float x)
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
}

#endif /* MG_MATH_H */
