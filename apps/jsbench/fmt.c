/*
 * ArgonOS - a complete snprintf family for programs that need C's printf
 * as written, not the subset apps/common/libc carries.
 *
 * The shim's formatter has no '*' width or precision, no 64-bit lengths and
 * fixed-point-only floats.  QuickJS recognises the "use strict" directive by
 * printing the token with "%.*s" - so with the shim, strict mode never
 * switched on and every script ran sloppy (found on the 2.8B: `this` was the
 * global object inside a strict function).  Linked before libc_shim.o, these
 * definitions win.
 *
 * Supported: flags - + space # 0; width and precision, either may be '*';
 * lengths hh h l ll z j t L; conversions d i u o x X c s p n % f F e E g G.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char *buf;
    size_t cap; /* bytes we may write, terminator included */
    size_t len; /* bytes that would have been written    */
} out_t;

static void put(out_t *o, char c)
{
    if (o->len + 1 < o->cap) {
        o->buf[o->len] = c;
    }
    o->len++;
}

static void pad(out_t *o, char c, int n)
{
    while (n-- > 0) {
        put(o, c);
    }
}

enum { F_LEFT = 1, F_PLUS = 2, F_SPACE = 4, F_ALT = 8, F_ZERO = 16 };

static void emit_number(out_t *o, const char *digits, int nd, const char *prefix,
                        int flags, int width, int prec)
{
    int np = (int)strlen(prefix);
    int zeros = prec > nd ? prec - nd : 0;
    int total = np + zeros + nd;
    if (!(flags & F_LEFT) && !((flags & F_ZERO) && prec < 0)) {
        pad(o, ' ', width - total);
    }
    for (int i = 0; i < np; i++) {
        put(o, prefix[i]);
    }
    if (!(flags & F_LEFT) && (flags & F_ZERO) && prec < 0) {
        pad(o, '0', width - total);
    }
    pad(o, '0', zeros);
    for (int i = 0; i < nd; i++) {
        put(o, digits[i]);
    }
    if (flags & F_LEFT) {
        pad(o, ' ', width - total);
    }
}

static void fmt_int(out_t *o, uint64_t v, int neg, int base, int upper,
                    int flags, int width, int prec)
{
    char tmp[24];
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int n = 0;
    if (!(v == 0 && prec == 0)) {
        do {
            tmp[n++] = dig[v % (unsigned)base];
            v /= (unsigned)base;
        } while (v);
    }
    char digits[24];
    for (int i = 0; i < n; i++) {
        digits[i] = tmp[n - 1 - i];
    }
    char prefix[4] = "";
    if (neg) {
        strcpy(prefix, "-");
    } else if (flags & F_PLUS) {
        strcpy(prefix, "+");
    } else if (flags & F_SPACE) {
        strcpy(prefix, " ");
    }
    if (flags & F_ALT) {
        if (base == 16 && n > 0) {
            strcat(prefix, upper ? "0X" : "0x");
        } else if (base == 8 && (n == 0 || digits[0] != '0')) {
            if (prec <= n) {
                prec = n + 1;
            }
        }
    }
    emit_number(o, digits, n, prefix, flags, width, prec);
}

/*
 * Floating point by repeated scaling in double.  Correct to about 15
 * significant digits, which is all printf callers here need (debug dumps,
 * "%.14g"); JavaScript's own Number->string goes through the engine's dtoa.
 */
/* The decimal exponent of v > 0, without rounding. */
static int exponent10(double v)
{
    int e = 0;
    while (v >= 1e16) { v /= 1e16; e += 16; }
    while (v >= 10.0) { v /= 10.0; e++; }
    while (v < 1e-16) { v *= 1e16; e -= 16; }
    while (v < 1.0) { v *= 10.0; e--; }
    return e;
}

static int decompose(double v, int ndig, char *digits, int *exp10)
{
    /* v > 0; produce ndig significant digits, rounded, and the exponent of
     * the first one */
    int e = 0;
    while (v >= 1e16) { v /= 1e16; e += 16; }
    while (v >= 10.0) { v /= 10.0; e++; }
    while (v < 1e-16) { v *= 1e16; e -= 16; }
    while (v < 1.0) { v *= 10.0; e--; }
    if (ndig > 17) {
        ndig = 17;
    }
    for (int i = 0; i < ndig; i++) {
        int d = (int)v;
        if (d > 9) d = 9;
        digits[i] = (char)('0' + d);
        v = (v - d) * 10.0;
    }
    /* round half to even when the rest is exactly one half, as C does */
    if (v > 5.0 || (v == 5.0 && ((digits[ndig - 1] - '0') & 1))) {
        int i = ndig - 1;
        while (i >= 0 && digits[i] == '9') {
            digits[i--] = '0';
        }
        if (i >= 0) {
            digits[i]++;
        } else {
            memmove(digits + 1, digits, (size_t)ndig - 1);
            digits[0] = '1';
            e++;
        }
    }
    *exp10 = e;
    return ndig;
}

static void fmt_float(out_t *o, double v, char conv, int flags, int width, int prec)
{
    char body[400];
    int bl = 0;
    int upper = (conv == 'F' || conv == 'E' || conv == 'G');
    int neg = 0;
    if (v != v) {
        const char *s = upper ? "NAN" : "nan";
        emit_number(o, s, 3, "", flags & ~F_ZERO, width, -1);
        return;
    }
    if (v < 0 || (v == 0 && 1.0 / v < 0)) {
        neg = 1;
        v = -v;
    }
    char prefix[2] = "";
    if (neg) prefix[0] = '-';
    else if (flags & F_PLUS) prefix[0] = '+';
    else if (flags & F_SPACE) prefix[0] = ' ';
    if (v > 1.7976931348623157e308) {
        const char *s = upper ? "INF" : "inf";
        emit_number(o, s, 3, prefix, flags & ~F_ZERO, width, -1);
        return;
    }
    if (prec < 0) {
        prec = 6;
    }
    char lc = (char)(conv | 32);
    int strip = 0;
    if (lc == 'g') {
        if (prec == 0) prec = 1;
        int e = 0;
        char d[20];
        if (v != 0) decompose(v, prec, d, &e);
        if (e < -4 || e >= prec) {
            lc = 'e';
            prec = prec - 1;
        } else {
            lc = 'f';
            prec = prec - 1 - e;
        }
        strip = !(flags & F_ALT);
    }
    if (lc == 'e') {
        char d[20];
        int e = 0, nd = prec + 1;
        if (v == 0) {
            memset(d, '0', sizeof d);
            if (nd > 17) nd = 17;
        } else {
            nd = decompose(v, nd, d, &e);
        }
        body[bl++] = d[0];
        if (prec > 0 || (flags & F_ALT)) body[bl++] = '.';
        for (int i = 1; i <= prec && bl < 360; i++) body[bl++] = i < nd ? d[i] : '0';
        if (strip) {
            while (bl > 1 && body[bl - 1] == '0') bl--;
            if (body[bl - 1] == '.') bl--;
        }
        body[bl++] = upper ? 'E' : 'e';
        body[bl++] = e < 0 ? '-' : '+';
        int ae = e < 0 ? -e : e;
        if (ae >= 100) body[bl++] = (char)('0' + ae / 100);
        body[bl++] = (char)('0' + ae / 10 % 10);
        body[bl++] = (char)('0' + ae % 10);
    } else {
        /* fixed.  d[] holds nd significant digits, d[0] at 10^e; the digit
         * at 10^k is d[e - k]. */
        char d[20];
        int e = 0, nd = 0;
        if (v != 0) {
            e = exponent10(v);
            int need = e + 1 + prec;             /* digits down to 10^-prec */
            if (need > 17) {
                need = 17;
            }
            if (need > 0) {
                nd = decompose(v, need, d, &e);  /* rounded at 10^-prec */
            } else if (need == 0) {
                /* below the last decimal: rounds to one unit there or to 0 */
                decompose(v, 1, d, &e);
                if (e == -prec - 1 && d[0] >= '5') {
                    d[0] = '1';
                    nd = 1;
                    e = -prec;
                }
            }
        }
        if (nd == 0 || e < 0) {
            body[bl++] = '0';
        } else {
            for (int k = e; k >= 0 && bl < 340; k--) {
                int i = e - k;
                body[bl++] = i < nd ? d[i] : '0';
            }
        }
        if (prec > 0 || (flags & F_ALT)) body[bl++] = '.';
        for (int j = 1; j <= prec && bl < 390; j++) {
            int i = e + j;                       /* digit at 10^-j */
            body[bl++] = (nd > 0 && i >= 0 && i < nd) ? d[i] : '0';
        }
        if (strip && prec > 0) {
            while (body[bl - 1] == '0') bl--;
            if (body[bl - 1] == '.') bl--;
        }
    }
    emit_number(o, body, bl, prefix, flags, width, -1);
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap)
{
    out_t o = {buf, cap, 0};
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(&o, *fmt);
            continue;
        }
        fmt++;
        int flags = 0, width = 0, prec = -1;
        for (;; fmt++) {
            if (*fmt == '-') flags |= F_LEFT;
            else if (*fmt == '+') flags |= F_PLUS;
            else if (*fmt == ' ') flags |= F_SPACE;
            else if (*fmt == '#') flags |= F_ALT;
            else if (*fmt == '0') flags |= F_ZERO;
            else break;
        }
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                flags |= F_LEFT;
                width = -width;
            }
            fmt++;
        } else {
            while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        }
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                if (prec < 0) prec = -1;
                fmt++;
            } else {
                while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
            }
        }
        int len = 0; /* 0 int, 1 long, 2 long long, -1 short, -2 char, 3 size_t */
        if (*fmt == 'h') { len = -1; fmt++; if (*fmt == 'h') { len = -2; fmt++; } }
        else if (*fmt == 'l') { len = 1; fmt++; if (*fmt == 'l') { len = 2; fmt++; } }
        else if (*fmt == 'z' || *fmt == 't') { len = 3; fmt++; }
        else if (*fmt == 'j') { len = 2; fmt++; }
        else if (*fmt == 'L') { fmt++; }
        char c = *fmt;
        if (c == '\0') {
            break;
        }
        switch (c) {
        case 'd':
        case 'i': {
            int64_t v;
            if (len == 2) v = va_arg(ap, long long);
            else if (len == 1) v = va_arg(ap, long);
            else if (len == 3) v = (int64_t)va_arg(ap, ptrdiff_t);
            else v = va_arg(ap, int);
            if (len == -1) v = (short)v;
            if (len == -2) v = (signed char)v;
            fmt_int(&o, v < 0 ? (uint64_t)(-(v + 1)) + 1 : (uint64_t)v, v < 0, 10, 0,
                    flags, width, prec);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            uint64_t v;
            if (len == 2) v = va_arg(ap, unsigned long long);
            else if (len == 1) v = va_arg(ap, unsigned long);
            else if (len == 3) v = va_arg(ap, size_t);
            else v = va_arg(ap, unsigned int);
            if (len == -1) v = (unsigned short)v;
            if (len == -2) v = (unsigned char)v;
            int base = c == 'u' ? 10 : c == 'o' ? 8 : 16;
            fmt_int(&o, v, 0, base, c == 'X', flags & ~(F_PLUS | F_SPACE), width, prec);
            break;
        }
        case 'p':
            fmt_int(&o, (uintptr_t)va_arg(ap, void *), 0, 16, 0, F_ALT, width, -1);
            break;
        case 'c': {
            char ch = (char)va_arg(ap, int);
            emit_number(&o, &ch, 1, "", flags & F_LEFT, width, -1);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL) s = "(null)";
            int n = 0;
            while (s[n] && (prec < 0 || n < prec)) n++;
            emit_number(&o, s, n, "", flags & F_LEFT, width, -1);
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            fmt_float(&o, va_arg(ap, double), c, flags, width, prec);
            break;
        case 'n':
            *va_arg(ap, int *) = (int)o.len;
            break;
        default:
            put(&o, c);
            break;
        }
    }
    if (cap > 0) {
        buf[o.len < cap ? o.len : cap - 1] = '\0';
    }
    return (int)o.len;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return n;
}

int vsprintf(char *buf, const char *fmt, va_list ap)
{
    return vsnprintf(buf, (size_t)-1 / 2, fmt, ap);
}

int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, (size_t)-1 / 2, fmt, ap);
    va_end(ap);
    return n;
}

int vfprintf(FILE *f, const char *fmt, va_list ap)
{
    char line[1024];
    int n = vsnprintf(line, sizeof line, fmt, ap);
    fputs(line, f);
    return n;
}

int fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(f, fmt, ap);
    va_end(ap);
    return n;
}

int vprintf(const char *fmt, va_list ap)
{
    return vfprintf(stdout, fmt, ap);
}

int printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return n;
}
