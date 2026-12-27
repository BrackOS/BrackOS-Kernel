#include "paging.h"
#include "vga.h"
#include "io.h"
#include "multiboot.h"
#include <stdint.h>

/* Page tables built by boot.s: 2 MB identity map of the first 4 GB */
extern uint64_t pdt[2048];

/* Section boundaries from linker.ld, and the stack guard page from boot.s */
extern char __kernel_start[], __text_start[], __text_end[];
extern char __rodata_start[], __rodata_end[], __kernel_bss_end[];
extern char stack_guard[];

#define PTE_P    (1ULL << 0)
#define PTE_RW   (1ULL << 1)
#define PTE_PS   (1ULL << 7)
#define PTE_NX   (1ULL << 63)

#define PAGE     4096ULL
#define LOW_MB   4                          /* first N MB are mapped with 4 KB pages */
#define LOW_PTS  (LOW_MB / 2)

static uint64_t pt_low[LOW_PTS][512] __attribute__((aligned(4096)));

static uint64_t nx_bit_value = 0;

/* ---- Device memory (MMIO) mappings ----
 * Tables come from static pools so this works before the memory manager is up
 * (the framebuffer is mapped first thing at boot). PML4 slot 0 is shared by
 * every address space, so these mappings are visible everywhere. */
#define PTE_PWT     (1ULL << 3)
#define PTE_PCD     (1ULL << 4)
#define PTE_PAT_4K  (1ULL << 7)
#define PDE_PAT_2M  (1ULL << 12)
#define TWO_MB      (2ULL * 1024 * 1024)
#define MMIO_LIMIT  (1ULL << 39)            /* PML4 slot 0 = first 512 GB */
/* Addresses below IDENT_LIMIT are mapped 1:1 (virtual == physical). Anything
 * higher (a 64-bit PCI BAR can sit at 768 GB or beyond) is mapped into a
 * window of virtual addresses at the top of slot 0. */
#define IDENT_LIMIT (480ULL << 30)
#define WIN_BASE    (480ULL << 30)
#define WIN_END     (512ULL << 30)
#define PHYS_LIMIT_BITS (1ULL << 52)

extern uint64_t pdpt[512];
#define MMIO_PDS 24
#define MMIO_PTS 32
static uint64_t pd_pool[MMIO_PDS][512] __attribute__((aligned(4096)));
static uint64_t pt_pool[MMIO_PTS][512] __attribute__((aligned(4096)));
static int pd_used = 0, pt_used = 0;

typedef struct { uint64_t base, size, virt; int mode; } mmio_win_t;
static uint64_t win_next = WIN_BASE;
#define MMIO_WINS 24
static mmio_win_t wins[MMIO_WINS];
static int nwins = 0;

/* NX bit for page table entries, or 0 if the CPU does not support it */
uint64_t paging_nx_bit(void) {
    return nx_bit_value;
}

static int cpu_has_nx(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u));
    if (a < 0x80000001u) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001u));
    return (d >> 20) & 1;
}

static uint64_t down(uint64_t x) { return x & ~(PAGE - 1); }
static uint64_t up(uint64_t x)   { return (x + PAGE - 1) & ~(PAGE - 1); }

void paging_init(void) {
    uint64_t end = (uint64_t)(uintptr_t)__kernel_bss_end;
    if (end > (uint64_t)LOW_MB * 1024 * 1024) {
        vga_print("PAGING: kernel larger than 4 MB, keeping boot mappings\n");
        return;
    }

    uint64_t nx = 0;
    if (cpu_has_nx()) {
        write_msr(0xC0000080, read_msr(0xC0000080) | (1u << 11));   /* EFER.NXE */
        nx = PTE_NX;
    }
    nx_bit_value = nx;

    /* Default for the first 4 MB: present, writable, not executable */
    for (int t = 0; t < LOW_PTS; t++) {
        for (int i = 0; i < 512; i++) {
            uint64_t phys = ((uint64_t)t * 512 + i) * PAGE;
            pt_low[t][i] = phys | PTE_P | PTE_RW | nx;
        }
    }

    #define PTE_OF(addr) pt_low[(addr) / (2 * 1024 * 1024)][((addr) / PAGE) % 512]

    PTE_OF(0ULL) = 0;                                               /* null page: not present */

    for (uint64_t a = down((uint64_t)(uintptr_t)__text_start);      /* code: read + execute */
         a < up((uint64_t)(uintptr_t)__text_end); a += PAGE) {
        PTE_OF(a) = a | PTE_P;
    }
    for (uint64_t a = down((uint64_t)(uintptr_t)__rodata_start);    /* constants: read only */
         a < up((uint64_t)(uintptr_t)__rodata_end); a += PAGE) {
        PTE_OF(a) = a | PTE_P | nx;
    }
    PTE_OF((uint64_t)(uintptr_t)stack_guard) = 0;                   /* stack guard page */

    /* Hook the two page tables into the page directory (first GB) */
    for (int t = 0; t < LOW_PTS; t++) {
        pdt[t] = (uint64_t)(uintptr_t)pt_low[t] | PTE_P | PTE_RW;
    }
    /* Everything else stays 2 MB pages, but never executable */
    if (nx) {
        for (int i = LOW_PTS; i < 2048; i++) pdt[i] |= nx;
        /* Device mappings made before this point (the framebuffer) need it too */
        for (int p = 0; p < pd_used; p++)
            for (int e = 0; e < 512; e++) if (pd_pool[p][e] & PTE_P) pd_pool[p][e] |= nx;
        for (int p = 0; p < pt_used; p++)
            for (int e = 0; e < 512; e++) if (pt_pool[p][e] & PTE_P) pt_pool[p][e] |= nx;
    }

    /* Make the CPU honour read-only pages in kernel mode, then flush the TLB */
    uint64_t cr0;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0 | (1ULL << 16)) : "memory");   /* CR0.WP */
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

/* ---- MMIO mapping implementation ---- */

static int pat_wc = -1;                      /* -1 unknown, 0 not available, 1 PAT entry 4 = WC */

static int pat_wc_available(void) {
    if (pat_wc >= 0) return pat_wc;
    uint32_t a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!((d >> 16) & 1)) { pat_wc = 0; return 0; }          /* no PAT */
    /* Default PAT is WB WT UC- UC WB WT UC- UC. Entry 4 (PAT=1, PCD=0, PWT=0) is
     * not used by anything else, so make it write-combining. */
    uint64_t pat = read_msr64(0x277);
    pat = (pat & ~(0xFFULL << 32)) | (0x01ULL << 32);
    __asm__ volatile("wbinvd" ::: "memory");
    write_msr(0x277, pat);
    pat_wc = 1;
    return 1;
}

static uint64_t cache_bits(int mode, int large) {
    if (mode == MMIO_WB) return 0;
    if (mode == MMIO_WC && pat_wc_available()) return large ? PDE_PAT_2M : PTE_PAT_4K;
    return PTE_PWT | PTE_PCD;                                  /* UC (also WC's fallback) */
}

static uint64_t *get_pde(uint64_t chunk) {
    uint64_t gb = chunk >> 30;
    if (gb < 4) return &pdt[chunk >> 21];
    if (!(pdpt[gb] & PTE_P)) {
        if (pd_used >= MMIO_PDS) return 0;
        pdpt[gb] = (uint64_t)(uintptr_t)pd_pool[pd_used++] | PTE_P | PTE_RW;
    }
    if (pdpt[gb] & PTE_PS) return 0;
    uint64_t *pd = (uint64_t *)(uintptr_t)(pdpt[gb] & 0x000FFFFFFFFFF000ULL);
    return &pd[(chunk >> 21) & 511];
}

/* Make sure this 2 MB block is described by a page table (splitting a large
 * page into 512 identical 4 KB pages if needed) and return that table. */
static uint64_t *pde_to_pt(uint64_t *pde, uint64_t chunk) {
    if ((*pde & PTE_P) && !(*pde & PTE_PS)) {
        uint64_t *pt = (uint64_t *)(uintptr_t)(*pde & 0x000FFFFFFFFFF000ULL);
        if (pt >= &pt_low[0][0] && pt < &pt_low[LOW_PTS][0]) return 0;   /* the kernel's own first 4 MB */
        return pt;
    }
    if (pt_used >= MMIO_PTS) return 0;
    uint64_t *pt = pt_pool[pt_used++];
    if (*pde & PTE_P) {
        uint64_t attrs = *pde & (PTE_P | PTE_RW | PTE_PWT | PTE_PCD | PTE_NX);
        if (*pde & PDE_PAT_2M) attrs |= PTE_PAT_4K;
        for (int i = 0; i < 512; i++) pt[i] = (chunk + (uint64_t)i * PAGE) | attrs;
    }
    *pde = (uint64_t)(uintptr_t)pt | PTE_P | PTE_RW;
    return pt;
}

/* Map [va, va+size) to physical [pa, pa+size). va and pa are page aligned and
 * congruent modulo 2 MB, so large pages can be used where whole 2 MB blocks fit. */
static int map_va(uint64_t va, uint64_t pa, uint64_t size, int mode) {
    uint64_t end = va + size;
    for (uint64_t a = va; a < end; ) {
        uint64_t chunk = a & ~(TWO_MB - 1), chunk_end = chunk + TWO_MB;
        uint64_t *pde = get_pde(chunk);
        if (!pde) return -1;
        if (a == chunk && end >= chunk_end) {                  /* the whole 2 MB block: one large page */
            uint64_t pa_chunk = pa + (a - va);
            if ((*pde & PTE_P) && !(*pde & PTE_PS)) {
                /* was split into 4 KB pages earlier: keep it that way */
                uint64_t *pt = pde_to_pt(pde, chunk);
                if (!pt) return -1;
                for (int i = 0; i < 512; i++)
                    pt[i] = (pa_chunk + (uint64_t)i * PAGE) | PTE_P | PTE_RW | nx_bit_value | cache_bits(mode, 0);
            } else {
                *pde = pa_chunk | PTE_P | PTE_RW | PTE_PS | nx_bit_value | cache_bits(mode, 1);
            }
            a = chunk_end;
            continue;
        }
        uint64_t *pt = pde_to_pt(pde, chunk);
        if (!pt) return -1;
        uint64_t stop = end < chunk_end ? end : chunk_end;
        for (; a < stop; a += PAGE) {
            pt[(a - chunk) / PAGE] = (pa + (a - va)) | PTE_P | PTE_RW | nx_bit_value | cache_bits(mode, 0);
        }
    }

    /* The memory type changed: write back stale cache lines, then flush the TLB */
    __asm__ volatile("wbinvd" ::: "memory");
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
    return 0;
}

/* Map device or firmware memory and return the virtual address to use for
 * `phys`. Below 480 GB that is phys itself. */
void *paging_ioremap(uint64_t phys, uint64_t size, int mode) {
    if (size == 0 || phys + size < phys || phys + size > PHYS_LIMIT_BITS) return 0;
    uint64_t pa = down(phys), span = up(phys + size) - pa, off = phys - pa;
    uint64_t va;
    if (pa + span <= IDENT_LIMIT) {
        if (pa < (uint64_t)LOW_MB * 1024 * 1024) return 0;     /* the kernel's own first 4 MB */
        va = pa;
    } else {
        va = win_next + ((pa - win_next) & (TWO_MB - 1));        /* same offset inside a 2 MB block as the physical address */
        if (va + span > WIN_END) return 0;
    }
    if (map_va(va, pa, span, mode) != 0) return 0;
    if (va != pa) win_next = va + span;
    if (nwins < MMIO_WINS) { wins[nwins].base = pa; wins[nwins].size = span; wins[nwins].virt = va; wins[nwins].mode = mode; nwins++; }
    return (void *)(uintptr_t)(va + off);
}

/* Identity-only variant for code that uses the physical address as a pointer */
int paging_map_mmio(uint64_t phys, uint64_t size, int mode) {
    if (phys + size > IDENT_LIMIT) return -1;
    return paging_ioremap(phys, size, mode) ? 0 : -1;
}

/* The page containing a device's registers must not be cached (the local APIC
 * and I/O APIC need this; cached register accesses are wrong on real hardware). */
int paging_make_uncached(uint64_t phys) {
    return paging_map_mmio(down(phys), PAGE, MMIO_UC);
}

void paging_print_mmio(void) {
    static const char *const names[] = { "uncached", "write-combining", "cached" };
    vga_print("Device memory mappings (identity-mapped below 480 GB, remapped above):\n");
    if (nwins == 0) vga_print("  none\n");
    for (int i = 0; i < nwins; i++) {
        vga_print("  "); vga_print_hex((uintptr_t)wins[i].base);
        vga_print(" + "); vga_print_hex((uintptr_t)wins[i].size);
        if (wins[i].virt != wins[i].base) { vga_print(" at "); vga_print_hex((uintptr_t)wins[i].virt); }
        vga_print("  ");
        vga_print(wins[i].mode == MMIO_WC && pat_wc != 1 ? "uncached (no PAT)" : names[wins[i].mode]);
        vga_print("\n");
    }
    vga_print("  table pools used: page directories ");
    vga_print_int(pd_used); vga_print("/"); vga_print_int(MMIO_PDS);
    vga_print(", page tables "); vga_print_int(pt_used); vga_print("/"); vga_print_int(MMIO_PTS);
    vga_print(pat_wc == 1 ? "; PAT write-combining on\n" : "; PAT write-combining off\n");
}

/* Map and exercise a bit of RAM above 4 GB (nothing else uses it) to prove that
 * the mapping code works for addresses the boot page tables do not cover. */
void paging_selftest(void) {
    const mb_mmap_tag_t *tag = (const mb_mmap_tag_t *)multiboot_find_tag(MB_TAG_MMAP);
    uint64_t test = 0;
    if (tag && tag->entry_size >= sizeof(mb_mmap_entry_t)) {
        uint32_t count = (tag->size - sizeof(mb_mmap_tag_t)) / tag->entry_size;
        const uint8_t *base = (const uint8_t *)tag + sizeof(mb_mmap_tag_t);
        for (uint32_t i = 0; i < count && !test; i++) {
            const mb_mmap_entry_t *e = (const mb_mmap_entry_t *)(base + (uint64_t)i * tag->entry_size);
            if (e->type != MB_MEM_AVAILABLE) continue;
            uint64_t lo = e->base < 0x100000000ULL ? 0x100000000ULL : e->base;
            lo = (lo + TWO_MB - 1) & ~(TWO_MB - 1);
            if (lo + 2 * TWO_MB <= e->base + e->length && lo < IDENT_LIMIT - 2 * TWO_MB) test = lo;
        }
    }
    if (!test) { vga_print("mmiotest: no RAM above 4 GB to test with (run QEMU with -m 4096 or more)\n"); return; }

    vga_print("mmiotest: using RAM at "); vga_print_hex((uintptr_t)test); vga_print("\n");
    int ok = 1;
    if (paging_map_mmio(test, TWO_MB, MMIO_WB) != 0) { vga_print("  2 MB page mapping failed\n"); ok = 0; }
    if (paging_map_mmio(test + TWO_MB + PAGE, 3 * PAGE, MMIO_WB) != 0) { vga_print("  4 KB page mapping failed\n"); ok = 0; }
    if (ok) {
        volatile uint64_t *a = (volatile uint64_t *)(uintptr_t)test;
        volatile uint64_t *b = (volatile uint64_t *)(uintptr_t)(test + TWO_MB + PAGE);
        for (int i = 0; i < 512; i++) { a[i * 128] = 0xA5A50000ULL + (uint64_t)i; }        /* strided across the 2 MB page */
        for (int i = 0; i < 1536; i++) { b[i] = 0x5A5A0000ULL + (uint64_t)i; }             /* all three 4 KB pages */
        for (int i = 0; i < 512 && ok; i++) if (a[i * 128] != 0xA5A50000ULL + (uint64_t)i) ok = 0;
        for (int i = 0; i < 1536 && ok; i++) if (b[i] != 0x5A5A0000ULL + (uint64_t)i) ok = 0;
        if (!ok) vga_print("  data read back wrong\n");
    }
    vga_print(ok ? "mmiotest: PASS (mappings above 4 GB work)\n" : "mmiotest: FAIL\n");
}
