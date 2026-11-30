#ifndef ENTROPY_H
#define ENTROPY_H

#include <stddef.h>
#include <stdint.h>

/* Random bytes for keys. Uses the CPU's RDRAND when it has one; otherwise it only has timing
 * noise (the timestamp counter, timer ticks, interrupt timing), which is much weaker and
 * should not be trusted against an attacker who can watch the machine boot. */
void entropy_add(uint64_t sample);               /* mix in an event (safe in interrupt context) */
void entropy_fill(uint8_t *out, size_t n);
int  entropy_has_rdrand(void);

#endif
