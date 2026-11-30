/* Boundary-tag allocator on top of brk(), with mmap for large blocks.
 *
 * Heap block:  [hdr 8][payload ...][ftr 8]   hdr == ftr == size | flags, size is a multiple of 16
 * Free blocks keep next/prev list links in the first 16 payload bytes. Payloads are 16-byte aligned.
 * Large blocks (>= MMAP_MIN) get their own mapping:  [pad 8][hdr 8][payload ...]  and are unmapped on free.
 */
#include "internal.h"
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#define F_ALLOC   1
#define F_MMAP    2
#define F_ALIGNED 4
#define FLAGS     7UL
#define MIN_BLOCK 32UL
#define MMAP_MIN  (256UL * 1024)
#define GROW_MIN  (128UL * 1024)
#define NBINS     280                 /* 64 exact-size bins below 1 KB, then 4 bins per power of two */
#define BM_WORDS  ((NBINS + 63) / 64)

typedef struct blk { size_t hdr; struct blk *next, *prev; } blk_t;

static char *heap_lo, *heap_hi;
static blk_t *bins[NBINS];
static uint64_t bin_bitmap[BM_WORDS];                 /* bit set = bin not empty */

static size_t round_up(size_t n, size_t a) { return (n + a - 1) & ~(a - 1); }
static size_t bsize(blk_t *b) { return b->hdr & ~FLAGS; }
static void set_hdr(blk_t *b, size_t size, size_t flags) {
    b->hdr = size | flags;
    *(size_t *)((char *)b + size - 8) = size | flags;
}
/* Bin for a block of this size (rounded down, so every block in a bin is at least the bin's lower bound) */
static int bin_of(size_t size) {
    if (size < 1024) return (int)(size >> 4);
    int lg = 63 - __builtin_clzl(size);
    int idx = 64 + (lg - 10) * 4 + (int)((size >> (lg - 2)) & 3);
    return idx >= NBINS ? NBINS - 1 : idx;
}
static void bin_insert(blk_t *b) {
    int i = bin_of(bsize(b));
    b->prev = NULL;
    b->next = bins[i];
    if (b->next) b->next->prev = b;
    bins[i] = b;
    bin_bitmap[i >> 6] |= 1ULL << (i & 63);
}
static void bin_remove(blk_t *b) {
    int i = bin_of(bsize(b));
    if (b->prev) b->prev->next = b->next; else bins[i] = b->next;
    if (b->next) b->next->prev = b->prev;
    if (!bins[i]) bin_bitmap[i >> 6] &= ~(1ULL << (i & 63));
}
/* First non-empty bin at or after i, or -1 */
static int bin_next(int i) {
    int w = i >> 6;
    uint64_t bits = bin_bitmap[w] & (~0ULL << (i & 63));
    for (;;) {
        if (bits) return (w << 6) + __builtin_ctzll(bits);
        if (++w >= BM_WORDS) return -1;
        bits = bin_bitmap[w];
    }
}

static void *map_chunk(size_t need) {
    size_t total = round_up(need + 16, 4096);
    long r = __syscall6(SYS_mmap, 0, (long)total, 3, 0x22, -1, 0);
    if ((unsigned long)r > (unsigned long)-4096L) return NULL;
    blk_t *b = (blk_t *)((char *)r + 8);
    b->hdr = total | F_MMAP | F_ALLOC;
    return (char *)b + 8;
}

/* Extend the heap by at least `need` bytes; the new space becomes a free block. */
static int heap_grow(size_t need) {
    size_t inc = round_up(need < GROW_MIN ? GROW_MIN : need, 4096);
    if (!heap_hi) {
        long cur = __sc1(SYS_brk, 0);
        if ((unsigned long)cur > (unsigned long)-4096L || cur == 0) return -1;
        long start = (cur + 15) & ~15L;
        start += 8;                                    /* payloads must land on 16 */
        if (__sc1(SYS_brk, start) < start) return -1;
        heap_lo = heap_hi = (char *)start;
    }
    long want = (long)(heap_hi + inc);
    long got = __sc1(SYS_brk, want);
    if (got < want) return -1;
    blk_t *b = (blk_t *)heap_hi;
    heap_hi += inc;
    set_hdr(b, inc, 0);
    if ((char *)b > heap_lo) {                         /* merge with a free block just below */
        size_t pf = *(size_t *)((char *)b - 8);
        if (!(pf & F_ALLOC)) {
            blk_t *p = (blk_t *)((char *)b - (pf & ~FLAGS));
            bin_remove(p);
            set_hdr(p, bsize(p) + inc, 0);
            b = p;
        }
    }
    bin_insert(b);
    return 0;
}

static void *take_block(blk_t *b, size_t need) {
    size_t sz = bsize(b);
    bin_remove(b);
    if (sz - need >= MIN_BLOCK) {
        set_hdr(b, need, F_ALLOC);
        blk_t *rest = (blk_t *)((char *)b + need);
        set_hdr(rest, sz - need, 0);
        bin_insert(rest);
    } else set_hdr(b, sz, F_ALLOC);
    return (char *)b + 8;
}

static void *alloc_from_heap(size_t need) {
    int i = bin_of(need);
    if (i >= 64) {                                     /* a large bin may hold blocks that are a little too small: probe a few */
        int probes = 0;
        for (blk_t *b = bins[i]; b && probes < 8; b = b->next, probes++) if (bsize(b) >= need) return take_block(b, need);
        i++;
    }
    i = bin_next(i);                                   /* every block in a later bin is big enough */
    return i < 0 ? NULL : take_block(bins[i], need);
}

void *malloc(size_t n) {
    if (n > (SIZE_MAX >> 2)) { errno = ENOMEM; return NULL; }
    size_t need = round_up(n + 16, 16);
    if (need < MIN_BLOCK) need = MIN_BLOCK;
    void *p;
    if (need >= MMAP_MIN) {
        p = map_chunk(need);
    } else {
        p = alloc_from_heap(need);
        if (!p && heap_grow(need) == 0) p = alloc_from_heap(need);
        if (!p) p = map_chunk(need);                   /* brk exhausted: fall back to a private mapping */
    }
    if (!p) errno = ENOMEM;
    return p;
}

/* Find the real block behind a pointer returned by aligned_alloc */
static blk_t *block_of(void *p) {
    blk_t *b = (blk_t *)((char *)p - 8);
    if (b->hdr & F_ALIGNED) b = (blk_t *)((char *)b - (b->hdr & ~FLAGS));
    return b;
}

size_t malloc_usable_size(void *p) {
    if (!p) return 0;
    blk_t *b = block_of(p);
    size_t total = bsize(b);
    size_t overhead = (b->hdr & F_MMAP) ? 16 : 16;
    size_t usable = total - overhead;
    return usable - (size_t)((char *)p - ((char *)b + 8));
}

void free(void *p) {
    if (!p) return;
    blk_t *b = block_of(p);
    size_t size = bsize(b);
    if (b->hdr & F_MMAP) { __sc2(SYS_munmap, (char *)b - 8, size); return; }
    set_hdr(b, size, 0);
    if ((char *)b > heap_lo) {
        size_t pf = *(size_t *)((char *)b - 8);
        if (!(pf & F_ALLOC)) {
            blk_t *pb = (blk_t *)((char *)b - (pf & ~FLAGS));
            bin_remove(pb);
            size += bsize(pb);
            b = pb;
            set_hdr(b, size, 0);
        }
    }
    blk_t *nb = (blk_t *)((char *)b + size);
    if ((char *)nb < heap_hi && !(nb->hdr & F_ALLOC)) {
        bin_remove(nb);
        size += bsize(nb);
        set_hdr(b, size, 0);
    }
    bin_insert(b);
}

void *calloc(size_t n, size_t m) {
    if (m && n > SIZE_MAX / m) { errno = ENOMEM; return NULL; }
    size_t total = n * m;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    if (n == 0) { free(p); return NULL; }
    blk_t *b = block_of(p);
    size_t usable = malloc_usable_size(p);
    if (n <= usable) return p;
    /* try to grow in place into a free block that follows (plain heap blocks only) */
    if (b == (blk_t *)((char *)p - 8) && !(b->hdr & (F_MMAP | F_ALIGNED))) {
        size_t need = round_up(n + 16, 16), size = bsize(b);
        blk_t *nb = (blk_t *)((char *)b + size);
        if ((char *)nb < heap_hi && !(nb->hdr & F_ALLOC) && size + bsize(nb) >= need) {
            size_t total = size + bsize(nb);
            bin_remove(nb);
            if (total - need >= MIN_BLOCK) {
                set_hdr(b, need, F_ALLOC);
                blk_t *rest = (blk_t *)((char *)b + need);
                set_hdr(rest, total - need, 0);
                bin_insert(rest);
            } else set_hdr(b, total, F_ALLOC);
            return p;
        }
    }
    void *q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, usable < n ? usable : n);
    free(p);
    return q;
}

int posix_memalign(void **out, size_t align, size_t n) {
    if (align < sizeof(void *) || (align & (align - 1))) return EINVAL;
    if (align <= 16) { void *p = malloc(n); if (!p) return ENOMEM; *out = p; return 0; }
    if (n > (SIZE_MAX >> 2) - align) return ENOMEM;
    char *raw = malloc(n + align + 16);
    if (!raw) return ENOMEM;
    uintptr_t a = ((uintptr_t)raw + 16 + align - 1) & ~(uintptr_t)(align - 1);
    char *p = (char *)a;
    blk_t *marker = (blk_t *)(p - 8);
    marker->hdr = (size_t)(p - raw) | F_ALIGNED;      /* distance back to the real payload */
    *out = p;
    return 0;
}

void *aligned_alloc(size_t align, size_t n) {
    void *p;
    int e = posix_memalign(&p, align, n);
    if (e) { errno = e; return NULL; }
    return p;
}
