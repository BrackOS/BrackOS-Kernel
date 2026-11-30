#ifndef CLOCK_H
#define CLOCK_H

#include <stdint.h>

/* Wall-clock and monotonic time for the system calls.
 * The RTC is read once (lazily); after that the 100 Hz timer advances the clock,
 * so the resolution is 10 ms. The RTC is assumed to hold UTC. */

uint64_t clock_monotonic_ns(void);     /* since boot */
uint64_t clock_realtime_ns(void);      /* since 1970-01-01 00:00:00 UTC */

/* Seconds since the Unix epoch for a calendar date (UTC). year is the full year (2026). */
int64_t clock_epoch_from_civil(int year, int month, int day, int hour, int min, int sec);

#endif
