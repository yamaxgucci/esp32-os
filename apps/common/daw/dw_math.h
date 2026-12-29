/*
 * QUILT's engine - the arithmetic it needs, without libm.
 *
 * No float is divided by another here or anywhere in the engine: on the ESP32
 * that is the instruction recip0.s, which QEMU does not have.  A quotient is a
 * product with dw_rcp().  host-tests/test_daw.c holds these to their errors.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#ifndef DW_MATH_H
#define DW_MATH_H

#include <stdint.h>

typedef union { float f; uint32_t u; int32_t i; } dw_bits;

static inline float dw_abs(float x) { return x < 0 ? -x : x; }
static inline float dw_min(float a, float b) { return a < b ? a : b; }
static inline float dw_max(float a, float b) { return a > b ? a : b; }
static inline float dw_clamp(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static inline int   dw_clampi(int x, int a, int b) { return x < a ? a : x > b ? b : x; }

/* 1/x to 2e-7 of itself; x is neither zero nor near it */
static inline float dw_rcp(float x)
{
    dw_bits b = { x };
    b.i = (int32_t)(0x7EF311C7u - (uint32_t)b.i);
    b.f *= 2.0f - x * b.f;
    b.f *= 2.0f - x * b.f;
    b.f *= 2.0f - x * b.f;
    return b.f;
}
static inline float dw_floor(float x)
{
    const float t = (float)(int32_t)x;
    return t > x ? t - 1.0f : t;
}
/* 2^x to 1e-5 of itself */
static inline float dw_exp2(float x)
{
    x = dw_clamp(x, -100.0f, 100.0f);
    const float n = dw_floor(x), f = x - n;
    dw_bits     b;
    b.i = ((int32_t)n + 127) << 23;
    return b.f * (1.0f + f * (0.693147f + f * (0.240227f + f * (0.0555033f + f * (0.0096780f + f * 0.0014447f)))));
}
/* to 1e-4; x > 0 */
static inline float dw_log2(float x)
{
    dw_bits b;
    b.f = x;
    int e = (int)(b.u >> 23 & 255) - 127;
    b.u = (b.u & 0x7FFFFFu) | 0x3F800000u;
    if (b.f > 1.4142136f) { b.f *= 0.5f; e++; }
    const float s = (b.f - 1.0f) * dw_rcp(b.f + 1.0f), q = s * s;
    return (float)e + s * (2.8853901f + q * (0.9617966f + q * (0.5770780f + q * 0.4121985f)));
}
/* sin(2 pi x) to 1e-4, any x below 2^20 */
static inline float dw_sin1(float x)
{
    x -= dw_floor(x + 0.5f);
    if (x > 0.25f) x = 0.5f - x;
    else if (x < -0.25f) x = -0.5f - x;
    const float y = x * x;
    return x * (6.2831853f + y * (-41.341702f + y * (81.605249f + y * (-76.70586f + y * 39.71067f))));
}
/* tan(pi x) for the filters, 0 <= x <= .45 */
static inline float dw_tanpi(float x)
{
    return dw_sin1(x * 0.5f) * dw_rcp(dw_sin1(0.25f + x * 0.5f));
}
/* a soft limit: x while it is small, never beyond 1 */
static inline float dw_soft(float x)
{
    x = dw_clamp(x, -1.5f, 1.5f);
    return x - x * x * x * (4.0f / 27.0f);
}
static inline uint32_t dw_rand(uint32_t *s) /* the state is never 0 */
{
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return *s = x;
}
static inline float dw_rand1(uint32_t *s) /* -1..1 */
{
    return (float)(int32_t)dw_rand(s) * 4.6566129e-10f;
}

#endif /* DW_MATH_H */
