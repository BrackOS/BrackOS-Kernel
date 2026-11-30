#include "entropy.h"
#include "crypto.h"
#include "tls.h"
#include "heap.h"
#include "timer.h"
#include "string.h"

static uint8_t pool[32];
static uint64_t counter;
static int rdrand_state = -1;                     /* -1 = not checked yet */

static int cpu_has_rdrand(void) {
    uint32_t a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return (c >> 30) & 1;
}

static int rdrand64(uint64_t *v) {
    for (int i = 0; i < 10; i++) {
        unsigned char ok;
        __asm__ volatile("rdrand %0; setc %1" : "=r"(*v), "=qm"(ok) : : "cc");
        if (ok) return 1;
    }
    return 0;
}

static uint64_t rdtsc64(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

int entropy_has_rdrand(void) {
    if (rdrand_state < 0) rdrand_state = cpu_has_rdrand();
    return rdrand_state;
}

void entropy_add(uint64_t sample) {
    uint8_t in[48];
    uint64_t t = rdtsc64();
    memcpy(in, pool, 32);
    memcpy(in + 32, &sample, 8);
    memcpy(in + 40, &t, 8);
    sha256(in, sizeof(in), pool);
}

void entropy_fill(uint8_t *out, size_t n) {
    int hw = entropy_has_rdrand();
    while (n) {
        uint8_t blk[32 + 8 + 8 + 8 + 32];
        size_t k = 0;
        memcpy(blk, pool, 32); k += 32;
        uint64_t t = rdtsc64(), ticks = timer_get_ticks(), c = counter++;
        memcpy(blk + k, &t, 8); k += 8;
        memcpy(blk + k, &ticks, 8); k += 8;
        memcpy(blk + k, &c, 8); k += 8;
        if (hw) {
            for (int i = 0; i < 4; i++) { uint64_t r = 0; rdrand64(&r); memcpy(blk + k, &r, 8); k += 8; }
        }
        uint8_t h[32], o[33], st[33];
        sha256(blk, k, h);
        memcpy(o, h, 32); o[32] = 1;                 /* output and next state come from different hashes, */
        memcpy(st, h, 32); st[32] = 2;               /* so what was handed out does not reveal the state */
        sha256(st, 33, pool);
        sha256(o, 33, h);
        size_t take = n < 32 ? n : 32;
        memcpy(out, h, take);
        out += take; n -= take;
    }
}

/* platform hooks for tls.c */
void tls_random(uint8_t *buf, size_t n) { entropy_fill(buf, n); }
void *tls_alloc(size_t n) { return kmalloc(n); }
void tls_free(void *p) { kfree(p); }
