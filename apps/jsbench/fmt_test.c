/*
 * fmt.c against the C library's own snprintf, on the PC:
 *   gcc -O1 -Dvsnprintf=my_vsnprintf -Dsnprintf=my_snprintf ... fmt.c -c
 * is awkward with the prototypes, so fmt.c is included with its names
 * renamed and compared call by call.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define vsnprintf my_vsnprintf
#define snprintf my_snprintf
#define vsprintf my_vsprintf
#define sprintf my_sprintf
#define vfprintf my_vfprintf
#define fprintf my_fprintf
#define vprintf my_vprintf
#define printf my_printf
#include "fmt.c"
#undef vsnprintf
#undef snprintf
#undef vsprintf
#undef sprintf
#undef vfprintf
#undef fprintf
#undef vprintf
#undef printf

static int fails, total;

#define T(...)                                                              \
    do {                                                                    \
        char a[256], b[256];                                                \
        int ra = my_snprintf(a, sizeof a, __VA_ARGS__);                     \
        int rb = snprintf(b, sizeof b, __VA_ARGS__);                        \
        total++;                                                            \
        if (ra != rb || strcmp(a, b) != 0) {                                \
            fails++;                                                        \
            printf("FAIL %-28s mine [%s] %d  libc [%s] %d\n", #__VA_ARGS__, \
                   a, ra, b, rb);                                           \
        }                                                                   \
    } while (0)

int main(void)
{
    T("%d %i %u", 42, -42, 42u);
    T("%5d|%-5d|%05d|%+d|% d", 42, 42, 42, 42, 42);
    T("%.3d|%8.3d|%-8.3d|%.0d", 7, 7, 7, 0);
    T("%x %X %#x %#o %o", 255u, 255u, 255u, 8u, 8u);
    T("%lld %llu %llx", (long long)-9007199254740993LL, 18446744073709551615ULL, 0xdeadbeefcafeULL);
    T("%zu %zd", (size_t)12345, (ptrdiff_t)-5);
    T("%hd %hhu", (short)-3, (unsigned char)250);
    T("%s|%10s|%-10s|%.2s|%.*s", "abc", "abc", "abc", "abc", 3, "use strict");
    T("%*d|%-*d|%.*d", 6, 1, 6, 1, 4, 1);
    T("%c%c|%3c|%-3c|", 'o', 'k', 'x', 'y');
    T("%%|%5%|");
    T("%f %f %f", 0.0, 1.5, -2.25);
    T("%.0f %.1f %.2f %.3f", 2.5, 0.05, 1.005, 123.4567);
    T("%10.4f|%-10.2f|%+.1f|%010.3f", 3.14159265, 2.5, 7.0, -1.5);
    T("%f %f", 1e10, 123456789.123456789);
    T("%.6f %.10f", 1e-7, 1.0 / 3.0);
    T("%e %E %.2e %.0e", 12345.678, 0.000123, 9.999, 5e10);
    T("%g %g %g %g", 100000.0, 1000000.0, 0.0001, 0.00001);
    T("%.14g %.14g %.3g %g", 3.14159265358979, 1e21, 0.000123456, 123456789.0);
    T("%#g %g %g", 1.0, 0.0, -0.0);
    T("%.0f %.0f %.0f", 0.4, 0.6, 1e-300);
    T("%5.1f|%-8.3e|", 9.96, 1.0);
    printf("fmt: %d failed of %d\n", fails, total);
    return fails != 0;
}
