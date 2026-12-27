#include "rtl8168.h"
#ifndef RTL_HOST_TEST
#include "pci.h"
#include "pmm.h"
#include "vmm.h"
#include "paging.h"
#include "io.h"
#include "string.h"
#include "vga.h"
#endif
#include <stdint.h>
#include <stddef.h>

/* ---- Registers (offsets into the 4 KB memory BAR) ---- */
#define R_IDR0        0x00      /* MAC address */
#define R_MAR0        0x08      /* multicast filter, 8 bytes */
#define R_TNPDS       0x20      /* normal-priority transmit ring, 64-bit address */
#define R_CHIPCMD     0x37
#define R_TXPOLL      0x38
#define R_INTRMASK    0x3C
#define R_INTRSTATUS  0x3E
#define R_TXCONFIG    0x40
#define R_RXCONFIG    0x44
#define R_CFG9346     0x50
#define R_PHYAR       0x60
#define R_PHYSTATUS   0x6C
#define R_RXMAXSIZE   0xDA
#define R_CPLUSCMD    0xE0
#define R_RDSAR       0xE4      /* receive ring, 64-bit address */
#define R_MAXTXPKT    0xEC

#define CMD_RESET     0x10
#define CMD_RXEN      0x08
#define CMD_TXEN      0x04
#define NPQ           0x40      /* TXPOLL: normal-priority queue has work */

#define PHYST_LINK    0x02

/* Descriptor ownership and framing (opts1) */
#define DESC_OWN      (1u << 31)
#define DESC_EOR      (1u << 30)         /* last descriptor of the ring */
#define DESC_FS       (1u << 29)
#define DESC_LS       (1u << 28)
#define RX_RES        (1u << 21)         /* receive error summary */
#define LEN_MASK      0x3FFF

#define RX_COUNT      32
#define TX_COUNT      16
#define BUF_SIZE      2048

typedef struct {
    uint32_t opts1, opts2;
    uint32_t addr_lo, addr_hi;
} __attribute__((packed)) desc_t;

#ifdef RTL_HOST_TEST
/* the test harness supplies the register model and DMA memory */
extern uint8_t  rtl_r8(uint32_t off);   extern uint16_t rtl_r16(uint32_t off);   extern uint32_t rtl_r32(uint32_t off);
extern void     rtl_w8(uint32_t off, uint8_t v); extern void rtl_w16(uint32_t off, uint16_t v); extern void rtl_w32(uint32_t off, uint32_t v);
extern void *rtl_dma_alloc(uint32_t frames, uint64_t *phys);
extern int  rtl_map_registers(void);
extern void rtl_udelay(unsigned us);
extern void rtl_print(const char *s);
#define R8(o)      rtl_r8(o)
#define R16(o)     rtl_r16(o)
#define R32(o)     rtl_r32(o)
#define W8(o, v)   rtl_w8((o), (v))
#define W16(o, v)  rtl_w16((o), (v))
#define W32(o, v)  rtl_w32((o), (v))
#define MEMCPY     __builtin_memcpy
#define MEMSET     __builtin_memset
#define PRINT(s)   rtl_print(s)
#else
static volatile uint8_t *regs;
#define R8(o)      (*(volatile uint8_t  *)(regs + (o)))
#define R16(o)     (*(volatile uint16_t *)(regs + (o)))
#define R32(o)     (*(volatile uint32_t *)(regs + (o)))
#define W8(o, v)   (*(volatile uint8_t  *)(regs + (o)) = (uint8_t)(v))
#define W16(o, v)  (*(volatile uint16_t *)(regs + (o)) = (uint16_t)(v))
#define W32(o, v)  (*(volatile uint32_t *)(regs + (o)) = (uint32_t)(v))
#define MEMCPY     memcpy
#define MEMSET     memset
#define PRINT(s)   vga_print(s)
static pci_dev_t dev;
#endif

static int ready;
static uint8_t mac[6];
static volatile desc_t *rx_ring, *tx_ring;
static uint8_t *rx_buf, *tx_buf;
static uint32_t rx_cur, tx_cur;
static nic_stats_t stats;

static inline void barrier(void) { __asm__ volatile("mfence" ::: "memory"); }

#ifndef RTL_HOST_TEST
static void udelay(unsigned us) { for (unsigned i = 0; i < us; i++) (void)inb(0x80); }
static void *dma_alloc(uint32_t frames, uint64_t *phys) {
    uint64_t p = frames == 1 ? pmm_alloc_frame() : pmm_alloc_frames(frames);
    if (!p) return 0;
    void *v = PHYS_TO_VIRT(p);
    memset(v, 0, (size_t)frames * 4096);
    *phys = p;
    return v;
}
#else
#define udelay rtl_udelay
#define dma_alloc rtl_dma_alloc
#endif

/* ---- PHY access through the PHYAR register ---- */
static int phy_write(int reg, uint16_t val) {
    W32(R_PHYAR, 0x80000000u | ((uint32_t)(reg & 0x1F) << 16) | val);
    for (int i = 0; i < 2000; i++) { udelay(20); if (!(R32(R_PHYAR) & 0x80000000u)) return 0; }
    return -1;
}

static void arm_rx(uint32_t i) {
    rx_ring[i].opts2 = 0;
    barrier();
    rx_ring[i].opts1 = DESC_OWN | (i == RX_COUNT - 1 ? DESC_EOR : 0) | BUF_SIZE;
}

static int hw_init(uint64_t ring_phys, uint64_t rxb_phys, uint64_t txb_phys) {
    for (int i = 0; i < RX_COUNT; i++) {
        uint64_t a = rxb_phys + (uint64_t)i * BUF_SIZE;
        rx_ring[i].addr_lo = (uint32_t)a; rx_ring[i].addr_hi = (uint32_t)(a >> 32);
        arm_rx((uint32_t)i);
    }
    for (int i = 0; i < TX_COUNT; i++) {
        uint64_t a = txb_phys + (uint64_t)i * BUF_SIZE;
        tx_ring[i].addr_lo = (uint32_t)a; tx_ring[i].addr_hi = (uint32_t)(a >> 32);
        tx_ring[i].opts1 = (i == TX_COUNT - 1) ? DESC_EOR : 0;
        tx_ring[i].opts2 = 0;
    }
    rx_cur = tx_cur = 0;
    barrier();

    W8(R_CFG9346, 0xC0);                                   /* unlock the configuration registers */
    W16(R_CPLUSCMD, (uint16_t)((R16(R_CPLUSCMD) & ~((1u << 6) | (1u << 5) | (1u << 4))) | (1u << 3)));   /* no VLAN/checksum offload; PCI multiple read/write */
    W16(R_RXMAXSIZE, 0x1FFF);
    W8(R_MAXTXPKT, 0x3B);

    /* Ring addresses: high half first, as the Linux driver does */
    W32(R_TNPDS + 4, (uint32_t)((ring_phys + 1024) >> 32));
    W32(R_TNPDS,     (uint32_t)(ring_phys + 1024));
    W32(R_RDSAR + 4, (uint32_t)(ring_phys >> 32));
    W32(R_RDSAR,     (uint32_t)ring_phys);

    W8(R_CHIPCMD, CMD_RXEN | CMD_TXEN);
    W32(R_TXCONFIG, (3u << 24) | (6u << 8));               /* normal inter-frame gap, 1024-byte DMA bursts */
    /* broadcast + our own address, no FIFO threshold, unlimited bursts; keep the reserved bits */
    W32(R_RXCONFIG, (R32(R_RXCONFIG) & 0xFF7E1880u) | 0x08 | 0x02 | (7u << 8) | (7u << 13));
    W32(R_MAR0, 0);
    W32(R_MAR0 + 4, 0);
    W8(R_CFG9346, 0x00);                                   /* lock again */

    W16(R_INTRMASK, 0);                                    /* polled */
    W16(R_INTRSTATUS, 0xFFFF);
    return 0;
}

#ifndef RTL_HOST_TEST
static const uint16_t supported[] = { 0x8168, 0x8169, 0x8161, 0x8136 };

int rtl8168_init(void) {
    ready = 0;
    const pci_dev_t *d = 0;
    for (unsigned i = 0; i < sizeof(supported) / sizeof(supported[0]) && !d; i++) d = pci_find(0x10EC, supported[i]);
    if (!d) return -1;
    dev = *d;

    /* The register window is the first memory BAR (BAR2 on PCIe chips, BAR1 on PCI ones) */
    uint64_t phys = 0;
    for (int i = 0; i < 6 && !phys; i++) {
        uint32_t bar = pci_read32(d->bus, d->dev, d->fn, (uint8_t)(0x10 + 4 * i));
        if (bar & 1) continue;                                          /* I/O BAR */
        uint64_t a = bar & ~0xFULL;
        if (((bar >> 1) & 3) == 2) { a |= (uint64_t)pci_read32(d->bus, d->dev, d->fn, (uint8_t)(0x14 + 4 * i)) << 32; i++; }
        if (a) phys = a;
    }
    if (!phys) { PRINT("RTL8168: no memory BAR assigned by the firmware\n"); return -2; }

    uint32_t cmd = pci_read32(d->bus, d->dev, d->fn, 0x04) & 0xFFFF;
    pci_write32(d->bus, d->dev, d->fn, 0x04, cmd | 0x06 | 0x400);     /* memory + bus master, INTx off */

    regs = (volatile uint8_t *)paging_ioremap(phys, 0x1000, MMIO_UC);
    if (!regs) { PRINT("RTL8168: cannot map the registers\n"); return -3; }
    if (R32(R_TXCONFIG) == 0xFFFFFFFFu) { PRINT("RTL8168: registers read all ones\n"); return -4; }

    W16(R_INTRMASK, 0);
    W8(R_CHIPCMD, CMD_RESET);
    int t;
    for (t = 0; t < 10000 && (R8(R_CHIPCMD) & CMD_RESET); t++) udelay(10);
    if (t >= 10000) { PRINT("RTL8168: reset did not finish\n"); return -5; }

    for (int i = 0; i < 6; i++) mac[i] = R8(R_IDR0 + i);
    if ((mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0) return -6;
#else
int rtl8168_init(void) {
    ready = 0;
    if (rtl_map_registers() != 0) return -3;
    W16(R_INTRMASK, 0);
    W8(R_CHIPCMD, CMD_RESET);
    int t;
    for (t = 0; t < 10000 && (R8(R_CHIPCMD) & CMD_RESET); t++) udelay(10);
    if (t >= 10000) return -5;
    for (int i = 0; i < 6; i++) mac[i] = R8(R_IDR0 + i);
#endif
    uint64_t ring_phys = 0, rxb_phys = 0, txb_phys = 0;
    uint8_t *rings = dma_alloc(1, &ring_phys);                       /* RX ring at 0, TX ring at 1024: both 256-byte aligned */
    rx_buf = dma_alloc(RX_COUNT * BUF_SIZE / 4096, &rxb_phys);
    tx_buf = dma_alloc(TX_COUNT * BUF_SIZE / 4096, &txb_phys);
    if (!rings || !rx_buf || !tx_buf) { PRINT("RTL8168: out of memory\n"); return -7; }
    rx_ring = (volatile desc_t *)rings;
    tx_ring = (volatile desc_t *)(rings + 1024);

    hw_init(ring_phys, rxb_phys, txb_phys);

    /* The firmware normally leaves the link up. If not, restart auto-negotiation. */
    if (!(R8(R_PHYSTATUS) & PHYST_LINK)) phy_write(0, 0x1200);

    __builtin_memset(&stats, 0, sizeof(stats));
    ready = 1;
    return 0;
}

const uint8_t *rtl8168_mac(void) { return mac; }
int rtl8168_link_up(void) { return ready && (R8(R_PHYSTATUS) & PHYST_LINK) != 0; }
void rtl8168_get_stats(nic_stats_t *out) { *out = stats; }
int rtl8168_irq_line(void) { return 0; }
uint32_t rtl8168_irq_count(void) { return 0; }
#ifndef RTL_HOST_TEST
void rtl8168_location(uint8_t *bus, uint8_t *d, uint8_t *fn) { *bus = dev.bus; *d = dev.dev; *fn = dev.fn; }
#else
void rtl8168_location(uint8_t *bus, uint8_t *d, uint8_t *fn) { *bus = 0; *d = 0; *fn = 0; }
#endif

int rtl8168_send(const void *frame, uint16_t len) {
    if (!ready || len == 0 || len > 1514) { stats.tx_dropped++; return -1; }
    volatile desc_t *d = &tx_ring[tx_cur];
    for (int i = 0; i < 200000 && (d->opts1 & DESC_OWN); i++) __asm__ volatile("pause");
    if (d->opts1 & DESC_OWN) { stats.tx_dropped++; return -1; }

    uint8_t *buf = tx_buf + (size_t)tx_cur * BUF_SIZE;
    MEMCPY(buf, frame, len);
    uint16_t out = len;
    if (out < 60) { MEMSET(buf + out, 0, 60 - out); out = 60; }

    d->opts2 = 0;
    barrier();
    d->opts1 = DESC_OWN | DESC_FS | DESC_LS | (tx_cur == TX_COUNT - 1 ? DESC_EOR : 0) | out;
    barrier();
    W8(R_TXPOLL, NPQ);                                          /* tell the chip there is something to send */
    tx_cur = (tx_cur + 1) % TX_COUNT;
    stats.tx_frames++;
    return 0;
}

void rtl8168_poll(void (*handler)(uint8_t *frame, uint16_t len)) {
    if (!ready) return;
    for (int n = 0; n < RX_COUNT; n++) {
        volatile desc_t *d = &rx_ring[rx_cur];
        uint32_t o = d->opts1;
        if (o & DESC_OWN) break;                                /* still the card's */
        barrier();
        uint32_t len = o & LEN_MASK;                            /* includes the 4-byte CRC */
        if ((o & (DESC_FS | DESC_LS)) == (DESC_FS | DESC_LS) && !(o & RX_RES) && len >= 18 && len <= BUF_SIZE) {
            stats.rx_frames++;
            if (handler) handler(rx_buf + (size_t)rx_cur * BUF_SIZE, (uint16_t)(len - 4));
        } else {
            stats.rx_dropped++;
        }
        arm_rx(rx_cur);                                         /* give the buffer back */
        rx_cur = (rx_cur + 1) % RX_COUNT;
    }
}
