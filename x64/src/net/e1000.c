#include "e1000.h"
#include "pci.h"
#include "pmm.h"
#include "vmm.h"
#include "paging.h"
#include "string.h"
#include "serial.h"
#include "idt.h"
#include "entropy.h"

/* ---- Registers ---- */
#define REG_CTRL    0x0000
#define REG_STATUS  0x0008
#define REG_EERD    0x0014
#define REG_ICR     0x00C0
#define REG_IMS     0x00D0
#define REG_IMC     0x00D8
#define REG_RCTL    0x0100
#define REG_TCTL    0x0400
#define REG_TIPG    0x0410
#define REG_RDBAL   0x2800
#define REG_RDBAH   0x2804
#define REG_RDLEN   0x2808
#define REG_RDH     0x2810
#define REG_RDT     0x2818
#define REG_TDBAL   0x3800
#define REG_TDBAH   0x3804
#define REG_TDLEN   0x3808
#define REG_TDH     0x3810
#define REG_TDT     0x3818
#define REG_MTA     0x5200
#define REG_RAL0    0x5400
#define REG_RAH0    0x5404

#define CTRL_ASDE   (1u << 5)
#define CTRL_SLU    (1u << 6)
#define CTRL_RST    (1u << 26)
#define CTRL_VME    (1u << 30)
#define CTRL_PHYRST (1u << 31)
#define CTRL_LRST   (1u << 3)

#define STATUS_LU   (1u << 1)

#define IMS_LSC     (1u << 2)            /* link status change */
#define IMS_RXDMT0  (1u << 4)            /* receive ring getting low */
#define IMS_RXO     (1u << 6)            /* receive overrun */
#define IMS_RXT0    (1u << 7)            /* frame received */

#define RCTL_EN     (1u << 1)
#define RCTL_BAM    (1u << 15)           /* accept broadcast; buffer size 2048 is the 0 encoding */
#define RCTL_SECRC  (1u << 26)           /* strip the CRC */

#define TCTL_EN     (1u << 1)
#define TCTL_PSP    (1u << 3)            /* pad short packets */

#define DESC_DD     0x01                 /* descriptor done */
#define RX_EOP      0x02
#define TX_CMD_EOP  0x01
#define TX_CMD_IFCS 0x02
#define TX_CMD_RS   0x08

#define RX_COUNT    32
#define TX_COUNT    16
#define BUF_SIZE    2048

typedef struct {
    uint64_t addr;
    uint16_t length;
    uint16_t csum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
} __attribute__((packed)) rx_desc_t;

typedef struct {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} __attribute__((packed)) tx_desc_t;

static volatile uint8_t *mmio;
static const uint16_t supported[] = { 0x100E, 0x100F, 0x1004 };

static pci_dev_t nic;
static int ready;
static uint8_t mac[6];

static volatile rx_desc_t *rx_ring;
static volatile tx_desc_t *tx_ring;
static uint8_t *rx_buf, *tx_buf;
static uint32_t rx_cur, tx_cur;
static e1000_stats_t stats;
static volatile uint32_t irq_events;
static int irq_line;                     /* 0 = polled only */

static inline uint32_t rd(uint32_t reg) { return *(volatile uint32_t *)(mmio + reg); }
static inline void wr(uint32_t reg, uint32_t v) { *(volatile uint32_t *)(mmio + reg) = v; }
static inline void barrier(void) { __asm__ volatile("mfence" ::: "memory"); }

/* Runs in interrupt context: only acknowledge the card. Frames are processed later by
 * net_poll() in normal context, where the heap and everything else are safe to use. */
static void e1000_irq(void) {
    if (!mmio) return;
    uint32_t icr = rd(REG_ICR);      /* reading clears the cause (the line is level triggered) */
    if (icr) { irq_events++; entropy_add(irq_events); }
}


static void spin(int n) { for (volatile int i = 0; i < n; i++) __asm__ volatile("pause"); }

/* Contiguous, zeroed DMA memory (identity-mapped, below 4 GB) */
static void *dma_alloc(uint32_t frames, uint64_t *phys) {
    uint64_t p = frames == 1 ? pmm_alloc_frame() : pmm_alloc_frames(frames);
    if (!p) return 0;
    void *v = PHYS_TO_VIRT(p);
    memset(v, 0, (size_t)frames * 4096);
    *phys = p;
    return v;
}

static int eeprom_read(int word) {
    wr(REG_EERD, 1u | ((uint32_t)word << 8));
    for (int i = 0; i < 100000; i++) {
        uint32_t v = rd(REG_EERD);
        if (v & (1u << 4)) return (int)(v >> 16);
    }
    return -1;
}

int e1000_init(void) {
    ready = 0;
    const pci_dev_t *d = 0;
    for (unsigned i = 0; i < sizeof(supported) / sizeof(supported[0]) && !d; i++)
        d = pci_find(0x8086, supported[i]);
    if (!d) return -1;
    nic = *d;

    uint32_t bar0 = pci_read32(d->bus, d->dev, d->fn, 0x10);
    if (bar0 & 1) return -2;                                   /* I/O BAR: not what we expect */
    if ((bar0 & 6) == 4 && pci_read32(d->bus, d->dev, d->fn, 0x14)) return -2;   /* above 4 GB */
    uint64_t phys = bar0 & ~0xFULL;
    if (!phys) return -3;                                      /* firmware left it unassigned */

    pci_enable(d, 1, 1);                                       /* memory space + bus master */

    /* The 128 KB register window must not be cached */
    if (paging_make_uncached(phys) != 0) return -4;
    if (paging_make_uncached(phys + 0x1FFFF) != 0) return -4;
    mmio = (volatile uint8_t *)PHYS_TO_VIRT(phys);

    /* Reset */
    wr(REG_IMC, 0xFFFFFFFFu);
    wr(REG_RCTL, 0);
    wr(REG_TCTL, TCTL_PSP);
    (void)rd(REG_STATUS);
    spin(10000);
    wr(REG_CTRL, rd(REG_CTRL) | CTRL_RST);
    int t;
    for (t = 0; t < 100000 && (rd(REG_CTRL) & CTRL_RST); t++) spin(10);
    if (t >= 100000) return -5;
    wr(REG_IMC, 0xFFFFFFFFu);
    (void)rd(REG_ICR);

    uint32_t ctrl = rd(REG_CTRL);
    ctrl |= CTRL_SLU | CTRL_ASDE;
    ctrl &= ~(CTRL_LRST | CTRL_PHYRST | CTRL_VME);
    wr(REG_CTRL, ctrl);

    /* MAC address: the receive-address registers are loaded from the EEPROM at reset */
    uint32_t ral = rd(REG_RAL0), rah = rd(REG_RAH0);
    if ((ral == 0 && (rah & 0xFFFF) == 0) || (ral == 0xFFFFFFFFu && (rah & 0xFFFF) == 0xFFFF)) {
        for (int i = 0; i < 3; i++) {
            int w = eeprom_read(i);
            if (w < 0) return -6;
            mac[2 * i] = (uint8_t)w;
            mac[2 * i + 1] = (uint8_t)(w >> 8);
        }
    } else {
        mac[0] = (uint8_t)ral;         mac[1] = (uint8_t)(ral >> 8);
        mac[2] = (uint8_t)(ral >> 16); mac[3] = (uint8_t)(ral >> 24);
        mac[4] = (uint8_t)rah;         mac[5] = (uint8_t)(rah >> 8);
    }
    wr(REG_RAL0, (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) | ((uint32_t)mac[2] << 16) | ((uint32_t)mac[3] << 24));
    wr(REG_RAH0, (uint32_t)mac[4] | ((uint32_t)mac[5] << 8) | (1u << 31));   /* address valid */
    for (int i = 0; i < 128; i++) wr(REG_MTA + 4 * i, 0);                    /* no multicast */

    /* Descriptor rings (one frame) and packet buffers */
    uint64_t ring_phys = 0, rxb_phys = 0, txb_phys = 0;
    uint8_t *rings = dma_alloc(1, &ring_phys);
    rx_buf = dma_alloc(RX_COUNT * BUF_SIZE / 4096, &rxb_phys);
    tx_buf = dma_alloc(TX_COUNT * BUF_SIZE / 4096, &txb_phys);
    if (!rings || !rx_buf || !tx_buf) return -7;
    rx_ring = (volatile rx_desc_t *)rings;                  /* 512 bytes at offset 0    */
    tx_ring = (volatile tx_desc_t *)(rings + 1024);         /* 256 bytes at offset 1024 */

    for (int i = 0; i < RX_COUNT; i++) { rx_ring[i].addr = rxb_phys + (uint64_t)i * BUF_SIZE; rx_ring[i].status = 0; }
    for (int i = 0; i < TX_COUNT; i++) { tx_ring[i].addr = txb_phys + (uint64_t)i * BUF_SIZE; tx_ring[i].status = DESC_DD; tx_ring[i].cmd = 0; }
    rx_cur = tx_cur = 0;

    wr(REG_RDBAL, (uint32_t)ring_phys);
    wr(REG_RDBAH, 0);
    wr(REG_RDLEN, RX_COUNT * sizeof(rx_desc_t));
    wr(REG_RDH, 0);
    wr(REG_RDT, RX_COUNT - 1);
    wr(REG_TDBAL, (uint32_t)(ring_phys + 1024));
    wr(REG_TDBAH, 0);
    wr(REG_TDLEN, TX_COUNT * sizeof(tx_desc_t));
    wr(REG_TDH, 0);
    wr(REG_TDT, 0);

    wr(REG_TIPG, 0x0060200A);                                /* standard copper inter-packet gap */
    wr(REG_TCTL, TCTL_EN | TCTL_PSP | (0x0Fu << 4) | (0x40u << 12));
    wr(REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);

    memset(&stats, 0, sizeof(stats));
    ready = 1;

    /* Interrupts: only on lines that PCI devices normally get; otherwise stay polled */
    irq_line = 0;
    uint8_t line = nic.irq_line;
    if (line == 5 || line == 9 || line == 10 || line == 11) {
        irq_register(line, e1000_irq);
        irq_enable_pci(line);
        irq_line = line;
        (void)rd(REG_ICR);
        wr(REG_IMS, IMS_RXT0 | IMS_RXDMT0 | IMS_RXO | IMS_LSC);
    }
    return 0;
}

int e1000_present(void) { return ready; }
const uint8_t *e1000_mac(void) { return mac; }
int e1000_link_up(void) { return ready && (rd(REG_STATUS) & STATUS_LU) != 0; }
void e1000_get_stats(e1000_stats_t *out) { *out = stats; }
void e1000_location(uint8_t *bus, uint8_t *dev, uint8_t *fn) { *bus = nic.bus; *dev = nic.dev; *fn = nic.fn; }

int e1000_send(const void *frame, uint16_t len) {
    if (!ready || len == 0 || len > 1514) { stats.tx_dropped++; return -1; }
    volatile tx_desc_t *d = &tx_ring[tx_cur];
    if (!(d->status & DESC_DD)) {                                /* previous use not finished: ring full */
        for (int i = 0; i < 200000 && !(d->status & DESC_DD); i++) __asm__ volatile("pause");
        if (!(d->status & DESC_DD)) { stats.tx_dropped++; return -1; }
    }

    uint8_t *buf = tx_buf + (size_t)tx_cur * BUF_SIZE;
    memcpy(buf, frame, len);
    uint16_t out = len;
    if (out < 60) { memset(buf + out, 0, 60 - out); out = 60; }      /* minimum Ethernet frame (without CRC) */

    d->length = out;
    d->cso = 0;
    d->css = 0;
    d->special = 0;
    d->cmd = TX_CMD_EOP | TX_CMD_IFCS | TX_CMD_RS;
    d->status = 0;
    tx_cur = (tx_cur + 1) % TX_COUNT;
    barrier();
    wr(REG_TDT, tx_cur);
    stats.tx_frames++;
    return 0;
}

void e1000_poll(void (*handler)(uint8_t *frame, uint16_t len)) {
    if (!ready) return;
    for (int n = 0; n < RX_COUNT; n++) {
        volatile rx_desc_t *d = &rx_ring[rx_cur];
        if (!(d->status & DESC_DD)) break;
        barrier();
        uint16_t len = d->length;
        if ((d->status & RX_EOP) && d->errors == 0 && len >= 14 && len <= BUF_SIZE) {
            stats.rx_frames++;
            if (handler) handler(rx_buf + (size_t)rx_cur * BUF_SIZE, len);
        } else {
            stats.rx_dropped++;
        }
        d->status = 0;
        barrier();
        wr(REG_RDT, rx_cur);                   /* hand the buffer back to the card */
        rx_cur = (rx_cur + 1) % RX_COUNT;
    }
}

int e1000_irq_line(void) { return irq_line; }
uint32_t e1000_irq_count(void) { return irq_events; }
