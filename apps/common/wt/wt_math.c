/* wt - see wt_math.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "wt_math.h"

float wt_log2(float x)
{
    wt_bits b = { x };
    int     e = (int)(b.u >> 23) - 127;
    b.u = (b.u & 0x007FFFFFu) | 0x3F800000u;       /* 1..2 */
    if (b.f > 1.4142135f) { b.f *= 0.5f; e++; }    /* .707..1.414 */
    const float t = (b.f - 1.0f) * wt_rcp(b.f + 1.0f), y = t * t; /* 2 atanh(t) / ln 2 */
    return (float)e + t * (2.8853900f + y * (0.9617967f + y * (0.5770780f + y * 0.4121986f)));
}
float wt_sqrt(float x)
{
    if (x <= 0) return 0;
    wt_bits b = { x };
    b.i = 0x5F375A86 - (b.i >> 1);
    const float h = x * 0.5f;
    b.f *= 1.5f - h * b.f * b.f;
    b.f *= 1.5f - h * b.f * b.f;
    b.f *= 1.5f - h * b.f * b.f;
    return x * b.f;
}
float wt_pow(float a, float b)
{
    if (b == 0) return 1;
    if (a == 0) return 0;
    if (a > 0) return wt_exp2(b * wt_log2(a));
    const float r = wt_exp2(b * wt_log2(-a));
    if (wt_floor(b) != b) return 0; /* not a real number */
    return (int32_t)b & 1 ? -r : r;
}
float wt_tanh(float x)
{
    if (x > 9) return 1;
    if (x < -9) return -1;
    if (wt_abs(x) < 0.1f) return x * (1.0f - x * x * (1.0f / 3 - x * x * (2.0f / 15)));
    const float e = wt_exp2(x * 2.8853901f);
    return (e - 1.0f) * wt_rcp(e + 1.0f);
}
