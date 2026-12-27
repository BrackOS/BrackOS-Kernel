#ifndef PAGING_H
#define PAGING_H

#include <stdint.h>

/* Tighten the boot page tables: unmap page 0 (null dereferences fault),
 * unmap a guard page under the kernel stack, make code read-only+executable,
 * make read-only data non-writable, and make everything else non-executable
 * (W^X). Uses the NX bit when the CPU has it. */
void paging_init(void);
uint64_t paging_nx_bit(void);
int paging_make_uncached(uint64_t phys);   /* the 4 KB page containing phys becomes uncached */

/* Cache types for device and framebuffer memory */
#define MMIO_UC  0     /* uncached: device registers */
#define MMIO_WC  1     /* write-combining: framebuffers (falls back to UC without PAT) */
#define MMIO_WB  2     /* normal cached memory (for firmware tables above 4 GB) */

/* Identity-map [phys, phys+size) with the given cache type. Works for any
 * address below 512 GB (including PCI BARs above 4 GB) and before or after
 * paging_init(). Uses 2 MB pages for fully covered 2 MB blocks and 4 KB pages
 * at the edges, so neighbouring RAM is never made slow. Returns 0 on success. */
int  paging_map_mmio(uint64_t phys, uint64_t size, int mode);
/* Same, for any physical address (below 2^52), returning the virtual address to
 * use. Equal to `phys` below 480 GB; above that it is a remapped window. NULL on failure. */
void *paging_ioremap(uint64_t phys, uint64_t size, int mode);
void paging_print_mmio(void);    /* the `mmio` command: list device mappings */
void paging_selftest(void);      /* the `mmiotest` command: check mappings above 4 GB */

#endif
