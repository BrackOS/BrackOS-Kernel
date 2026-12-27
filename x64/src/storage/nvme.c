#include "nvme.h"
#include "blockdev.h"
#include "pci.h"
#include "paging.h"
#include "pmm.h"
#include "timer.h"
#include "multiboot.h"
#include "string.h"
#include "serial.h"
#include "vga.h"
#include <stdint.h>

/* ---- controller registers ---- */
#define REG_CAP    0x00      /* 64-bit */
#define REG_VS     0x08
#define REG_INTMS  0x0C
#define REG_CC     0x14
#define REG_CSTS   0x1C
#define REG_AQA    0x24
#define REG_ASQ    0x28      /* 64-bit */
#define REG_ACQ    0x30      /* 64-bit */
#define REG_DB     0x1000    /* doorbells */

#define CC_EN      (1u << 0)
#define CSTS_RDY   (1u << 0)
#define CSTS_CFS   (1u << 1)

#define ADMIN_ENTRIES 16
#define IO_ENTRIES    32
#define DATA_PAGES    32                   /* 128 KB bounce buffer for every transfer */
#define DATA_BYTES    (DATA_PAGES * 4096)
#define MAX_NS        4

typedef struct {
    uint8_t  opcode, flags;
    uint16_t cid;
    uint32_t nsid;
    uint64_t rsvd;
    uint64_t mptr;
    uint64_t prp1, prp2;
    uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
} __attribute__((packed)) nv_cmd_t;

typedef struct {
    uint32_t dw0, dw1, dw2, dw3;           /* dw3: CID [15:0], phase [16], status [31:17] */
} nv_cqe_t;

typedef struct {
    nv_cmd_t *sq;
    volatile nv_cqe_t *cq;
    uint16_t entries, qid, sq_tail, cq_head;
    uint8_t  phase;
} nv_queue_t;

typedef struct {
    uint32_t nsid;
    uint32_t lbs;                          /* logical block size in bytes: 512..4096 */
    uint64_t blocks;
    int      writable;
} nv_ns_t;

static volatile uint8_t *regs;
static uint32_t stride;                    /* doorbell stride in bytes */
static nv_queue_t aq, iq;
static uint8_t *data;                      /* bounce buffer (identity mapped: virtual == physical) */
static uint64_t *prplist;
static uint8_t *scratch;                   /* 4 KB for Identify results */
static uint32_t chunk_bytes = DATA_BYTES;
static uint16_t cid_counter;
static int dead = 0;
static nv_ns_t nss[MAX_NS];
static int nns = 0;

/* ---- register access ---- */
static uint32_t rd32(uint32_t off) { return *(volatile uint32_t *)(regs + off); }
static void wr32(uint32_t off, uint32_t v) { *(volatile uint32_t *)(regs + off) = v; }
static uint64_t rd64(uint32_t off) { return (uint64_t)rd32(off) | ((uint64_t)rd32(off + 4) << 32); }
static void wr64(uint32_t off, uint64_t v) { wr32(off, (uint32_t)v); wr32(off + 4, (uint32_t)(v >> 32)); }

static inline void mfence(void) { __asm__ volatile("mfence" ::: "memory"); }

/* ---- time ---- */
static uint64_t ms_to_ticks(uint32_t ms) { return ms / 10 + 2; }          /* the system tick is 100 Hz */

/* ---- command submission (one command at a time, polled) ---- */
static uint32_t last_status;

static int nv_cmd(nv_queue_t *q, nv_cmd_t *c, uint32_t timeout_ms) {
    if (dead) return -1;
    c->cid = ++cid_counter ? cid_counter : ++cid_counter;
    q->sq[q->sq_tail] = *c;
    q->sq_tail = (uint16_t)((q->sq_tail + 1) % q->entries);
    mfence();
    wr32(REG_DB + (2u * q->qid) * stride, q->sq_tail);

    uint64_t t0 = timer_get_ticks(), limit = ms_to_ticks(timeout_ms);
    for (uint64_t spin = 0; ; spin++) {
        volatile nv_cqe_t *e = &q->cq[q->cq_head];
        uint32_t dw3 = e->dw3;
        if (((dw3 >> 16) & 1) == q->phase) {
            q->cq_head = (uint16_t)(q->cq_head + 1);
            if (q->cq_head == q->entries) { q->cq_head = 0; q->phase ^= 1; }
            wr32(REG_DB + (2u * q->qid + 1) * stride, q->cq_head);
            last_status = dw3 >> 17;
            return last_status ? -2 : 0;
        }
        if (timer_get_ticks() - t0 > limit || spin > 400000000ULL) {
            dead = 1;                      /* the queue state is unknown now: stop using this controller */
            serial_print("NVMe: command timed out, controller disabled\n");
            return -1;
        }
    }
}

static void step_failed(const char *what, int rc) {
    vga_print("NVMe: "); vga_print(what); vga_print(" failed");
    if (rc == -2) { vga_print(" (status 0x"); static const char h[] = "0123456789ABCDEF";
        char b[4] = { h[(last_status >> 4) & 15], h[last_status & 15], ')', 0 }; vga_print(b); }
    else if (rc == -1) vga_print(" (timeout or controller error)");
    vga_print("\n");
}

static int admin(uint8_t opcode, uint32_t nsid, uint64_t prp1, uint32_t d10, uint32_t d11) {
    nv_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.opcode = opcode; c.nsid = nsid; c.prp1 = prp1; c.cdw10 = d10; c.cdw11 = d11;
    return nv_cmd(&aq, &c, 5000);
}

/* ---- memory ---- */
static void *dma_alloc(uint32_t pages) {
    uint64_t p = pmm_alloc_frames(pages);
    if (!p) return 0;
    memset((void *)(uintptr_t)p, 0, (size_t)pages * 4096);
    return (void *)(uintptr_t)p;
}

/* ---- block I/O through the bounce buffer ---- */
static int blocks_io(nv_ns_t *ns, int write, uint64_t lba, uint32_t nblocks) {
    uint32_t bytes = nblocks * ns->lbs;
    uint64_t base = (uint64_t)(uintptr_t)data;
    nv_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.opcode = write ? 0x01 : 0x02;
    c.nsid = ns->nsid;
    c.prp1 = base;
    c.prp2 = bytes <= 4096 ? 0 : (bytes <= 8192 ? base + 4096 : (uint64_t)(uintptr_t)prplist);
    c.cdw10 = (uint32_t)lba;
    c.cdw11 = (uint32_t)(lba >> 32);
    c.cdw12 = nblocks - 1;
    return nv_cmd(&iq, &c, 10000);
}

static int flush_ns(nv_ns_t *ns) {
    nv_cmd_t c;
    memset(&c, 0, sizeof(c));
    c.opcode = 0x00; c.nsid = ns->nsid;
    return nv_cmd(&iq, &c, 10000);
}

/* The block layer speaks 512-byte sectors; namespaces may use bigger blocks. */
static int nv_read(void *ctx, uint64_t lba, uint32_t n, void *buf) {
    nv_ns_t *ns = ctx;
    uint32_t unit = ns->lbs / 512;
    uint64_t first = lba / unit, last = (lba + n - 1) / unit;
    uint32_t chunk = chunk_bytes / ns->lbs;
    for (uint64_t b = first; b <= last; ) {
        uint32_t nb = (last - b + 1 < chunk) ? (uint32_t)(last - b + 1) : chunk;
        if (blocks_io(ns, 0, b, nb) != 0) return -1;
        uint64_t s0 = lba > b * unit ? lba : b * unit;
        uint64_t e = (b + nb) * unit, s1 = lba + n < e ? lba + n : e;
        memcpy((uint8_t *)buf + (s0 - lba) * 512, data + (s0 - b * unit) * 512, (size_t)(s1 - s0) * 512);
        b += nb;
    }
    return 0;
}

static int nv_write(void *ctx, uint64_t lba, uint32_t n, void *buf) {
    nv_ns_t *ns = ctx;
    if (!ns->writable) return -1;
    uint32_t unit = ns->lbs / 512;
    uint64_t first = lba / unit, last = (lba + n - 1) / unit;
    uint32_t chunk = chunk_bytes / ns->lbs;
    for (uint64_t b = first; b <= last; ) {
        uint32_t nb = (last - b + 1 < chunk) ? (uint32_t)(last - b + 1) : chunk;
        uint64_t cs = b * unit, ce = (b + nb) * unit;
        uint64_t s0 = lba > cs ? lba : cs, s1 = lba + n < ce ? lba + n : ce;
        if (s0 != cs || s1 != ce) {                      /* partly covered: keep the other sectors */
            if (blocks_io(ns, 0, b, nb) != 0) return -1;
        }
        memcpy(data + (s0 - cs) * 512, (uint8_t *)buf + (s0 - lba) * 512, (size_t)(s1 - s0) * 512);
        if (blocks_io(ns, 1, b, nb) != 0) return -1;
        b += nb;
    }
    return flush_ns(ns);
}

/* ---- bring-up ---- */
static int wait_ready(int want, uint32_t timeout_ms) {
    uint64_t t0 = timer_get_ticks(), limit = ms_to_ticks(timeout_ms);
    for (uint64_t spin = 0; ; spin++) {
        uint32_t s = rd32(REG_CSTS);
        if (s & CSTS_CFS) return -1;
        if (((s & CSTS_RDY) != 0) == want) return 0;
        if (timer_get_ticks() - t0 > limit || spin > 400000000ULL) return -1;
    }
}

static void trim(char *s) {
    int n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == 0)) s[--n] = 0;
}

static int controller_init(const pci_dev_t *d) {
    uint32_t bar0 = pci_read32(d->bus, d->dev, d->fn, 0x10);
    if (bar0 & 1) return -1;                                 /* I/O BAR: not an NVMe register window */
    uint64_t phys = bar0 & ~0xFULL;
    if (((bar0 >> 1) & 3) == 2) phys |= (uint64_t)pci_read32(d->bus, d->dev, d->fn, 0x14) << 32;
    if (phys == 0) return -1;

    /* Memory decoding and DMA on; legacy INTx off since we poll */
    uint16_t cmd = pci_read16(d->bus, d->dev, d->fn, 0x04);
    pci_write32(d->bus, d->dev, d->fn, 0x04, (uint32_t)(cmd | 0x06 | 0x400));

    /* Registers plus the doorbells for queue ids 0 and 1 */
    uint64_t cap_probe_size = 0x2000;
    regs = (volatile uint8_t *)paging_ioremap(phys, cap_probe_size, MMIO_UC);
    if (!regs) {
        vga_print("NVMe: cannot map the registers at "); vga_print_hex((uintptr_t)phys); vga_print("\n"); return -1; }

    uint64_t cap = rd64(REG_CAP);
    if (cap == ~0ULL) { vga_print("NVMe: registers read all ones (device not responding)\n"); return -1; }
    stride = 4u << ((cap >> 32) & 0xF);
    uint32_t need = REG_DB + 4 * stride + 8;
    if (need > cap_probe_size) {
        regs = (volatile uint8_t *)paging_ioremap(phys, (need + 0xFFF) & ~0xFFFu, MMIO_UC);
        if (!regs) return -1;
    }
    if (!((cap >> 37) & 1)) { vga_print("NVMe: controller has no NVM command set\n"); return -1; }
    if (((cap >> 48) & 0xF) != 0) { vga_print("NVMe: needs bigger than 4 KB pages, unsupported\n"); return -1; }
    uint32_t to_ms = (uint32_t)((cap >> 24) & 0xFF) * 500;
    if (to_ms < 1000) to_ms = 1000;
    if (to_ms > 20000) to_ms = 20000;

    /* Firmware (and GRUB's UEFI driver) may have left it running: stop it first */
    wr32(REG_INTMS, 0xFFFFFFFFu);
    uint32_t cc = rd32(REG_CC);
    if (cc & CC_EN) {
        wr32(REG_CC, cc & ~CC_EN);
        if (wait_ready(0, to_ms) != 0) { vga_print("NVMe: controller will not reset\n"); return -1; }
    }

    uint8_t *asq = dma_alloc(1), *acq = dma_alloc(1), *isq = dma_alloc(1), *icq = dma_alloc(1);
    data = dma_alloc(DATA_PAGES);
    prplist = dma_alloc(1);
    scratch = dma_alloc(1);
    if (!asq || !acq || !isq || !icq || !data || !prplist || !scratch) { vga_print("NVMe: out of memory\n"); return -1; }
    for (int i = 0; i < DATA_PAGES - 1; i++) prplist[i] = (uint64_t)(uintptr_t)data + 4096ull * (uint64_t)(i + 1);

    aq = (nv_queue_t){ (nv_cmd_t *)asq, (volatile nv_cqe_t *)acq, ADMIN_ENTRIES, 0, 0, 0, 1 };
    iq = (nv_queue_t){ (nv_cmd_t *)isq, (volatile nv_cqe_t *)icq, IO_ENTRIES, 1, 0, 0, 1 };

    wr32(REG_AQA, ((ADMIN_ENTRIES - 1) << 16) | (ADMIN_ENTRIES - 1));
    wr64(REG_ASQ, (uint64_t)(uintptr_t)asq);
    wr64(REG_ACQ, (uint64_t)(uintptr_t)acq);
    /* 64-byte submission and 16-byte completion entries, 4 KB pages, NVM command set */
    wr32(REG_CC, (6u << 16) | (4u << 20) | CC_EN);
    if (wait_ready(1, to_ms) != 0) { vga_print("NVMe: controller did not become ready\n"); return -1; }

    /* Identify controller */
    int rc;
    if ((rc = admin(0x06, 0, (uint64_t)(uintptr_t)scratch, 1, 0)) != 0) { step_failed("identify controller", rc); return -1; }
    char model[41];
    memcpy(model, scratch + 24, 40); model[40] = 0; trim(model);
    uint8_t mdts = scratch[77];
    uint32_t nn = *(uint32_t *)(scratch + 516);
    if (mdts && (4096u << mdts) < chunk_bytes) chunk_bytes = 4096u << mdts;

    /* One I/O queue pair */
    if ((rc = admin(0x09, 0, 0, 0x07, 0)) != 0) { step_failed("set number of queues", rc); return -1; }
    if ((rc = admin(0x05, 0, (uint64_t)(uintptr_t)icq, ((IO_ENTRIES - 1) << 16) | 1, 1)) != 0) { step_failed("create I/O completion queue", rc); return -1; }
    if ((rc = admin(0x01, 0, (uint64_t)(uintptr_t)isq, ((IO_ENTRIES - 1) << 16) | 1, (1u << 16) | 1)) != 0) { step_failed("create I/O submission queue", rc); return -1; }

    /* Namespaces */
    int writable = multiboot_cmdline_has("nvmewrite");
    if (nn > MAX_NS * 2) nn = MAX_NS * 2;
    for (uint32_t id = 1; id <= nn && nns < MAX_NS; id++) {
        memset(scratch, 0, 4096);
        if (admin(0x06, id, (uint64_t)(uintptr_t)scratch, 0, 0) != 0) continue;
        uint64_t nsze = *(uint64_t *)scratch;
        uint8_t flbas = scratch[26];
        uint32_t lbaf = *(uint32_t *)(scratch + 128 + 4 * (flbas & 0xF));
        uint16_t ms = (uint16_t)(lbaf & 0xFFFF);
        uint32_t lbads = (lbaf >> 16) & 0xFF;
        if (nsze == 0 || lbads < 9 || lbads > 12) continue;
        if ((flbas & 0x10) && ms) continue;                  /* metadata interleaved with data: not supported */
        nv_ns_t *ns = &nss[nns];
        ns->nsid = id; ns->lbs = 1u << lbads; ns->blocks = nsze; ns->writable = writable;

        char label[44];
        size_t n = strlen(model);
        if (n > 34) n = 34;
        memcpy(label, model, n);
        label[n++] = ' '; label[n++] = 'n'; label[n++] = 's'; label[n++] = (char)('0' + (id % 10)); label[n] = 0;
        int slot = blk_register(-1, "NVMe", label, nsze * (ns->lbs / 512), nv_read, nv_write, ns, writable);
        if (slot >= 0) nns++;
    }
    return 0;
}

void nvme_init(void) {
    for (int i = 0; i < pci_count(); i++) {
        const pci_dev_t *d = pci_get(i);
        if (d->class_code != 0x01 || d->subclass != 0x08 || d->prog_if != 0x02) continue;
        vga_print("NVMe: controller at PCI ");
        vga_print_int(d->bus); vga_print(":"); vga_print_int(d->dev); vga_print("."); vga_print_int(d->fn);
        vga_print("\n");
        if (controller_init(d) != 0) {
            vga_print("NVMe: initialisation failed\n");
        } else {
            vga_print(multiboot_cmdline_has("nvmewrite")
                      ? "NVMe: WRITES ENABLED (nvmewrite)\n"
                      : "NVMe: disks are read-only (add 'nvmewrite' to the GRUB command line to allow writes)\n");
        }
        return;                                              /* one controller is enough for now */
    }
}
