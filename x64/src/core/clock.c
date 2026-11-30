#include "clock.h"
#include "rtc.h"
#include "timer.h"

#define NS_PER_TICK 10000000ULL         /* the PIT runs at ~100 Hz */

/* Days from 1970-01-01 to y-m-d (proleptic Gregorian; Howard Hinnant's algorithm) */
static int64_t days_from_civil(int64_t y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t clock_epoch_from_civil(int year, int month, int day, int hour, int min, int sec) {
    return days_from_civil(year, month, day) * 86400 + hour * 3600 + min * 60 + sec;
}

uint64_t clock_monotonic_ns(void) {
    return timer_get_ticks() * NS_PER_TICK;
}

static int      have_base;
static uint64_t base_epoch_ns;          /* wall clock at base_mono_ns */
static uint64_t base_mono_ns;

uint64_t clock_realtime_ns(void) {
    if (!have_base) {
        rtc_time_t t = rtc_get_time();
        int64_t s = clock_epoch_from_civil(t.year, t.month, t.day, t.hour, t.minute, t.second);
        if (s < 0) s = 0;
        base_epoch_ns = (uint64_t)s * 1000000000ULL;
        base_mono_ns = clock_monotonic_ns();
        have_base = 1;
    }
    return base_epoch_ns + (clock_monotonic_ns() - base_mono_ns);
}
