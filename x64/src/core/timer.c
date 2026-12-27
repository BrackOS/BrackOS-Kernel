#include "timer.h"
#include "io.h"
#include "rtc.h"
#include "sched.h"

timer_t system_timer = {0, 0, 0};

/* Initialize PIT (Programmable Interval Timer) for ~100Hz */
void timer_init(void) {
    /* Program PIT channel 0 for square wave, binary mode */
    /* Command: channel 0, both bytes, square wave, binary */
    outb(PIT_COMMAND, 0x34);
    
    /* Send reload value (low byte first, then high byte) */
    /* This sets frequency to ~100 Hz (10ms per tick) */
    outb(PIT_CHANNEL0, PIT_RELOAD & 0xFF);
    outb(PIT_CHANNEL0, (PIT_RELOAD >> 8) & 0xFF);
}

/* IRQ0 handler - called by IDT on timer interrupt */
void timer_irq_handler(void) {
    system_timer.ticks++;
    system_timer.milliseconds += 10; /* Each tick is ~10ms */
    
    /* Update system uptime once a second (~100 ticks at 100 Hz).
     * A small wraparound counter instead of "% 100" on the tick count. */
    system_timer.tick_in_second++;
    if (system_timer.tick_in_second >= 100) {
        system_timer.tick_in_second = 0;
        rtc_update_uptime();
    }
}

static int timer_ok = 1;

int timer_alive(void) { return timer_ok; }

/* Do ticks really arrive? Waits without relying on them: a port 0x80 read takes about 1 us. */
void timer_check(void) {
    uint64_t start = *(volatile uint64_t *)&system_timer.ticks;
    timer_ok = 0;
    for (int i = 0; i < 2000000 && !timer_ok; i++) {
        (void)inb(0x80);
        if (*(volatile uint64_t *)&system_timer.ticks >= start + 2) timer_ok = 1;
    }
}

/* Get number of ticks since boot */
uint64_t timer_get_ticks(void) {
    return system_timer.ticks;
}

/* Get milliseconds since boot */
uint32_t timer_get_milliseconds(void) {
    return system_timer.milliseconds;
}

/* Sleep for specified milliseconds */
void timer_sleep_ms(uint32_t ms) {
    uint32_t target = system_timer.milliseconds + ms;
    while (system_timer.milliseconds < target);
}

/* Sleep for specified ticks */
void timer_sleep_ticks(uint64_t ticks) {
    uint64_t target = system_timer.ticks + ticks;
    while (system_timer.ticks < target) {
        if (sched_ready_count() > 0) sched_yield();
        else __asm__ volatile("hlt");      /* interrupts are on: the next tick wakes us */
    }
}
