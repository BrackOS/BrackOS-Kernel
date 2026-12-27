#include "fpu.h"
#include "string.h"
#include <stdint.h>

static uint8_t clean_state[512] __attribute__((aligned(16)));

void fpu_init(void) {
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~((1ULL << 2) | (1ULL << 3));  /* EM off: the FPU is there; TS off: no lazy-switch trap */
    cr0 |= (1ULL << 1) | (1ULL << 5);     /* MP on; NE on: x87 errors raise #MF instead of the legacy IRQ 13 */
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");

    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 9) | (1ULL << 10); /* OSFXSR | OSXMMEXCPT: SSE allowed in user mode */
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");

    __asm__ volatile("fninit");
    /* Firmware may leave MXCSR with exceptions unmasked or odd rounding. Start
     * from the architectural reset value: all SSE exceptions masked. */
    uint32_t mxcsr = 0x1F80;
    __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
    __asm__ volatile("fxsave (%0)" : : "r"(clean_state) : "memory");
}

void fpu_save(void *area)          { __asm__ volatile("fxsave (%0)" : : "r"(area) : "memory"); }
void fpu_restore(const void *area) { __asm__ volatile("fxrstor (%0)" : : "r"(area) : "memory"); }
void fpu_reset_state(void *area)   { memcpy(area, clean_state, 512); }
