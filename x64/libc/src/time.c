/* Time. There are no time zones: local time is UTC. */
#include "internal.h"
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

time_t time(time_t *t) {
    struct timespec ts;
    time_t v = clock_gettime(CLOCK_REALTIME, &ts) == 0 ? ts.tv_sec : (time_t)-1;
    if (t) *t = v;
    return v;
}
clock_t clock(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) != 0) return (clock_t)-1;
    return (clock_t)(ts.tv_sec * 1000000L + ts.tv_nsec / 1000);
}
double difftime(time_t a, time_t b) { return (double)(a - b); }
int timespec_get(struct timespec *ts, int base) { return base == TIME_UTC && clock_gettime(CLOCK_REALTIME, ts) == 0 ? base : 0; }

static const char *const wdays[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *const months[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };

struct tm *gmtime_r(const time_t *tp, struct tm *tm) {
    long long t = *tp;
    long long days = t / 86400, rem = t % 86400;
    if (rem < 0) { rem += 86400; days--; }
    tm->tm_hour = (int)(rem / 3600); tm->tm_min = (int)(rem % 3600 / 60); tm->tm_sec = (int)(rem % 60);
    long long w = (days + 4) % 7;
    tm->tm_wday = (int)(w < 0 ? w + 7 : w);
    /* civil_from_days */
    long long z = days + 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    long long doe = z - era * 146097;
    long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = yoe + era * 400;
    long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long long mp = (5 * doy + 2) / 153;
    int d = (int)(doy - (153 * mp + 2) / 5 + 1);
    int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    if (m <= 2) y++;
    tm->tm_year = (int)(y - 1900); tm->tm_mon = m - 1; tm->tm_mday = d;
    int leap = (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
    static const int cum[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    tm->tm_yday = cum[m - 1] + d - 1 + (leap && m > 2);
    tm->tm_isdst = 0; tm->tm_gmtoff = 0; tm->tm_zone = "UTC";
    return tm;
}
struct tm *gmtime(const time_t *t) { static struct tm tm; return gmtime_r(t, &tm); }
struct tm *localtime_r(const time_t *t, struct tm *out) { return gmtime_r(t, out); }
struct tm *localtime(const time_t *t) { return gmtime(t); }

time_t timegm(struct tm *tm) {
    long long y = tm->tm_year + 1900LL, mon = tm->tm_mon;
    y += mon / 12; mon %= 12;
    if (mon < 0) { mon += 12; y--; }
    long long m = mon + 1;
    long long yy = y - (m <= 2);
    long long era = (yy >= 0 ? yy : yy - 399) / 400;
    long long yoe = yy - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + 0;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = era * 146097 + doe - 719468 + (tm->tm_mday - 1);
    long long t = days * 86400 + tm->tm_hour * 3600LL + tm->tm_min * 60LL + tm->tm_sec;
    time_t r = (time_t)t;
    gmtime_r(&r, tm);                                  /* normalise the fields */
    return r;
}
time_t mktime(struct tm *tm) { return timegm(tm); }

static void two(char **p, int v) { *(*p)++ = (char)('0' + v / 10 % 10); *(*p)++ = (char)('0' + v % 10); }

char *asctime(const struct tm *tm) {
    static char buf[32];
    snprintf(buf, sizeof(buf), "%.3s %.3s%3d %.2d:%.2d:%.2d %d\n", wdays[(unsigned)tm->tm_wday % 7], months[(unsigned)tm->tm_mon % 12],
             tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec, 1900 + tm->tm_year);
    return buf;
}
char *ctime(const time_t *t) { return asctime(gmtime(t)); }

size_t strftime(char *s, size_t max, const char *fmt, const struct tm *tm) {
    size_t n = 0;
    char tmp[64];
    for (const char *p = fmt; *p; p++) {
        const char *src = NULL;
        if (*p != '%') { tmp[0] = *p; tmp[1] = 0; src = tmp; }
        else {
            p++;
            if (*p == 'E' || *p == 'O') p++;
            char *q = tmp;
            switch (*p) {
            case 'a': src = wdays[(unsigned)tm->tm_wday % 7]; snprintf(tmp, sizeof(tmp), "%.3s", src); src = tmp; break;
            case 'A': src = wdays[(unsigned)tm->tm_wday % 7]; break;
            case 'b': case 'h': snprintf(tmp, sizeof(tmp), "%.3s", months[(unsigned)tm->tm_mon % 12]); src = tmp; break;
            case 'B': src = months[(unsigned)tm->tm_mon % 12]; break;
            case 'c': strftime(tmp, sizeof(tmp), "%a %b %e %H:%M:%S %Y", tm); src = tmp; break;
            case 'C': two(&q, (1900 + tm->tm_year) / 100); *q = 0; src = tmp; break;
            case 'd': two(&q, tm->tm_mday); *q = 0; src = tmp; break;
            case 'D': strftime(tmp, sizeof(tmp), "%m/%d/%y", tm); src = tmp; break;
            case 'e': snprintf(tmp, sizeof(tmp), "%2d", tm->tm_mday); src = tmp; break;
            case 'F': strftime(tmp, sizeof(tmp), "%Y-%m-%d", tm); src = tmp; break;
            case 'H': two(&q, tm->tm_hour); *q = 0; src = tmp; break;
            case 'I': two(&q, tm->tm_hour % 12 ? tm->tm_hour % 12 : 12); *q = 0; src = tmp; break;
            case 'j': snprintf(tmp, sizeof(tmp), "%03d", tm->tm_yday + 1); src = tmp; break;
            case 'm': two(&q, tm->tm_mon + 1); *q = 0; src = tmp; break;
            case 'M': two(&q, tm->tm_min); *q = 0; src = tmp; break;
            case 'n': src = "\n"; break;
            case 'p': src = tm->tm_hour >= 12 ? "PM" : "AM"; break;
            case 'r': strftime(tmp, sizeof(tmp), "%I:%M:%S %p", tm); src = tmp; break;
            case 'R': strftime(tmp, sizeof(tmp), "%H:%M", tm); src = tmp; break;
            case 's': { struct tm c = *tm; snprintf(tmp, sizeof(tmp), "%ld", (long)timegm(&c)); src = tmp; break; }
            case 'S': two(&q, tm->tm_sec); *q = 0; src = tmp; break;
            case 't': src = "\t"; break;
            case 'T': case 'X': strftime(tmp, sizeof(tmp), "%H:%M:%S", tm); src = tmp; break;
            case 'u': snprintf(tmp, sizeof(tmp), "%d", tm->tm_wday ? tm->tm_wday : 7); src = tmp; break;
            case 'w': snprintf(tmp, sizeof(tmp), "%d", tm->tm_wday); src = tmp; break;
            case 'x': strftime(tmp, sizeof(tmp), "%m/%d/%y", tm); src = tmp; break;
            case 'y': two(&q, (1900 + tm->tm_year) % 100); *q = 0; src = tmp; break;
            case 'Y': snprintf(tmp, sizeof(tmp), "%d", 1900 + tm->tm_year); src = tmp; break;
            case 'z': src = "+0000"; break;
            case 'Z': src = "UTC"; break;
            case '%': src = "%"; break;
            default: tmp[0] = '%'; tmp[1] = *p; tmp[2] = 0; src = tmp; if (!*p) p--; break;
            }
        }
        size_t l = strlen(src);
        if (n + l >= max) return 0;
        memcpy(s + n, src, l);
        n += l;
    }
    if (n >= max) return 0;
    s[n] = 0;
    return n;
}
