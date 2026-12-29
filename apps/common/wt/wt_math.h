/*
 * wt - the arithmetic it needs, without libm.
 *
 * Nothing here, and nothing in the engine, divides one float by another: on
 * the ESP32 that is the instruction recip0.s, which QEMU does not have, so a
 * program that divides stops at its first sound there.  A quotient is a product
 * with wt_rcp().  Errors are said with each function; host-tests/test_wt.c
 * holds them to it.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef WT_MATH_H
#define WT_MATH_H

#include <stdint.h>

typedef union { float f; uint32_t u; int32_t i; } wt_bits;

static inline float wt_abs(float x) { return x < 0 ? -x : x; }
static inline float wt_min(float a, float b) { return a < b ? a : b; }
static inline float wt_max(float a, float b) { return a > b ? a : b; }
static inline float wt_clamp(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static inline int   wt_clampi(int x, int a, int b) { return x < a ? a : x > b ? b : x; }

/* 1/x, to 1e-7 of itself; x is not zero and not tiny */
static inline float wt_rcp(float x)
{
    wt_bits b = { x };
    b.i = (int32_t)(0x7EF311C7u - (uint32_t)b.i);
    b.f *= 2.0f - x * b.f;
    b.f *= 2.0f - x * b.f;
    b.f *= 2.0f - x * b.f;
    return b.f;
}
/* the largest whole number not above x, |x| < 2^31 */
static inline float wt_floor(float x)
{
    const float t = (float)(int32_t)x;
    return t > x ? t - 1.0f : t;
}
/* 2^x, to 3e-6 of itself; x is held to -120..120 */
static inline float wt_exp2(float x)
{
    x = wt_clamp(x, -120.0f, 120.0f);
    const float   n = wt_floor(x), f = x - n;
    const wt_bits b = { .i = ((int32_t)n + 127) << 23 };
    return b.f * (1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013267f + f * f * 0.0001782f)))));
}
/* sin(2 pi x), to 3e-6; any x below 2^20 */
static inline float wt_sin1(float x)
{
    x -= wt_floor(x + 0.5f); /* -.5 .. .5 */
    if (x > 0.25f) x = 0.5f - x;
    else if (x < -0.25f) x = -0.5f - x;
    const float y = x * x;
    return x * (6.2831853f + y * (-41.341702f + y * (81.605249f + y * (-76.7058597f + y * (42.0586939f + y * -15.0946426f)))));
}
float wt_log2(float x);         /* x > 0; to 2e-6 */
float wt_sqrt(float x);         /* 0 below 0; to 1e-6 of itself */
float wt_pow(float a, float b); /* a > 0, or b whole */
float wt_tanh(float x);         /* to 1e-5 */

static inline uint32_t wt_rand(uint32_t *s) /* xorshift; the state is never 0 */
{
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}
static inline float wt_rand1(uint32_t *s) { return (float)(wt_rand(s) >> 8) * (1.0f / 16777216.0f); } /* 0..1 */

#endif /* WT_MATH_H */
