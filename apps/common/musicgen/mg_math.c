/* MUSICGEN - double-precision functions for the composer.  See mg_math.h.
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "mg_math.h"

double mg_floor(double x)
{
    const double k = (double)(int32_t)x; /* every caller is far below 2^31 */
    return x < k ? k - 1.0 : k;
}

double mg_round(double x) { return mg_floor(x + 0.5); }

double mg_exp(double x)
{
    union { double d; int64_t i; } u;
    if (x < -700.0) return 0.0;
    const double k = mg_floor(x * 1.4426950408889634 + 0.5);
    const double r = (x - k * 0.693147180369123816490) - k * 1.90821492927058770002e-10;
    double s = 1.0;
    for (int n = 14; n > 0; n--) s = 1.0 + s * r / n;
    u.d = s;
    u.i = (int64_t)((uint64_t)u.i + ((uint64_t)(int64_t)(int32_t)k << 52));
    return u.d;
}

static double mg_log(double x)
{
    union { double d; int64_t i; } u;
    u.d = x;
    int32_t e = (int32_t)((u.i >> 52) & 2047) - 1023;
    u.i = (u.i & 0x000fffffffffffffLL) | 0x3ff0000000000000LL;
    double m = u.d;
    if (m > 1.4142135623730951) { m *= 0.5; e++; }
    const double s = (m - 1.0) / (m + 1.0), q = s * s;
    double t = 0.0;
    for (int n = 23; n > 0; n -= 2) t = t * q + 1.0 / n;
    return e * 0.693147180559945309417 + 2.0 * s * t;
}

double mg_pow(double a, double b)
{
    if (b == 0.0) return 1.0;
    if (a <= 0.0) return 0.0;
    return mg_exp(b * mg_log(a));
}

double mg_sin(double x)
{
    const double k = mg_floor(x * 0.31830988618379067 + 0.5);
    const double r = (x - k * 3.141592025756836) - k * 6.278329573009626e-7;
    const double q = r * r;
    double s = 1.0;
    for (int n = 20; n > 1; n -= 2) s = 1.0 - s * q / (double)(n * (n + 1));
    s *= r;
    return ((int32_t)k & 1) ? -s : s;
}
