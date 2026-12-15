/*
 * The few hosted-system calls QuickJS-ng makes that neither newlib nor
 * apps/common/libc answers on ArgonOS: the clock, and newlib's reentrancy
 * structure (reached by its time conversions for errno and the time zone).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
 */
#include <argon/argon.h>

#include <reent.h>
#include <sys/time.h>
#include <time.h>

static struct _reent s_reent;

struct _reent *__getreent(void) { return &s_reent; }

/* libm's domain errors land here; it comes after libc on the link line. */
int *__errno(void) { return &s_reent._errno; }

/*
 * Wall time is the system clock where it has been set (`date sync`), and the
 * monotonic microsecond counter on top of whatever that says.  Date.now()
 * only has to move forward and be roughly right.
 */
int gettimeofday(struct timeval *tv, void *tz)
{
    (void)tz;
    uint64_t us = (uint64_t)ag_micros();
    tv->tv_sec = (time_t)(us / 1000000u);
    tv->tv_usec = (suseconds_t)(us % 1000000u);
    return 0;
}

int clock_gettime(clockid_t id, struct timespec *ts)
{
    (void)id;
    uint64_t us = (uint64_t)ag_micros();
    ts->tv_sec = (time_t)(us / 1000000u);
    ts->tv_nsec = (long)(us % 1000000u) * 1000;
    return 0;
}

/*
 * Calendar conversions in UTC, here rather than newlib's: its localtime_r
 * goes through tzset, which reads TZ with getenv and parses it with sscanf -
 * and that chain brings newlib's own malloc, stdio and sbrk with it.  The
 * board has no time zone setting to honour yet, so local time is UTC.
 */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

struct tm *gmtime_r(const time_t *t, struct tm *tm)
{
    int64_t s = (int64_t)*t;
    int64_t days = s >= 0 ? s / 86400 : -((-s + 86399) / 86400);
    int64_t rem = s - days * 86400;
    tm->tm_hour = (int)(rem / 3600);
    tm->tm_min = (int)(rem % 3600 / 60);
    tm->tm_sec = (int)(rem % 60);
    tm->tm_wday = (int)((days % 7 + 11) % 7); /* 1970-01-01 was a Thursday */
    int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
    tm->tm_year = (int)(y - 1900);
    tm->tm_mon = (int)m - 1;
    tm->tm_mday = (int)d;
    tm->tm_yday = (int)(days - days_from_civil(y, 1, 1));
    tm->tm_isdst = 0;
    return tm;
}

struct tm *localtime_r(const time_t *t, struct tm *tm)
{
    return gmtime_r(t, tm);
}

time_t mktime(struct tm *tm)
{
    int64_t y = (int64_t)tm->tm_year + 1900;
    int64_t mon = tm->tm_mon;
    y += mon / 12;
    mon %= 12;
    if (mon < 0) {
        mon += 12;
        y--;
    }
    int64_t s = days_from_civil(y, (unsigned)mon + 1, 1) * 86400 +
                (int64_t)(tm->tm_mday - 1) * 86400 + (int64_t)tm->tm_hour * 3600 +
                (int64_t)tm->tm_min * 60 + tm->tm_sec;
    time_t r = (time_t)s;
    gmtime_r(&r, tm);
    return r;
}

double difftime(time_t a, time_t b) { return (double)a - (double)b; }
