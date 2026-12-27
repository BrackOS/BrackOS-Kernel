#include "rtl8139.h"
#include "pci.h"
#include "pmm.h"
#include "vmm.h"
#include "io.h"
#include "string.h"
#include "vga.h"
#include <stdint.h>

/* ---- Registers (I/O port offsets) ---- */
#define R_IDR0     0x00      /* MAC address, 6 bytes */
#define R_TSD0     0x10      /* transmit status of descriptor 0..3 (stride 4) */
#define R_TSAD0    0x20      /* transmit start address of descriptor 0..3 */
#define R_RBSTART  0x30      /* receive buffer physical address */
#define R_CMD      0x37
#define R_CAPR     0x38      /* current address of packet read */
#define R_IMR      0x3C
#define R_ISR      0x3E
#define R_TCR      0x40
#define R_RCR      0x44
#define R_CONFIG1  0x52
#define R_MSR      0x58

#define CMD_BUFE   0x01      /* receive buffer empty */
#define CMD_TE     0x04
#define CMD_RE     0x08
#define CMD_RST    0x10

/* accept broadcast + frames for our address; WRAP lets the last frame run past the
 * end of the ring instead of splitting; unlimited DMA burst; no FIFO threshold */
#define RCR_VALUE  (0x08 | 0x02 | 0x80 | (7u << 8) | (7u << 13))
#define TCR_VALUE  ((3u << 24) | (7u << 8))          /* normal inter-frame gap, unlimited DMA burst */

#define TSD_OWN    (1u << 13)                        /* set by the card when it is done with the buffer */

#define RX_RING    8192
#define RX_ALLOC   (RX_RING + 16 + 1536)             /* the ring, a header, and room for one frame past the end */
#define TX_COUNT   4
#define TX_BUF     2048

static uint16_t io;
static pci_dev_t dev;
static int ready;
static uint8_t mac[6];
static uint8_t *rx_buf, *tx_buf;
static uint64_t rx_phys, tx_phys;
static uint32_t rx_off, tx_cur;
static nic_stats_t stats;

static void *dma_alloc(uint32_t frames, uint64_t *phys) {
    uint64_t p = frames == 1 ? pmm_alloc_frame() : pmm_alloc_frames(frames);
    if (!p) return 0;
    void *v = PHYS_TO_VIRT(p);
    memset(v, 0, (size_t)frames * 4096);
    *phys = p;
    return v;
}

static void udelay(unsigned us) { for (unsigned i = 0; i < us; i++) (void)inb(0x80); }

static void rx_start(void) {
    rx_off = 0;
    outl(io + R_RBSTART, (uint32_t)rx_phys);
    outb(io + R_CMD, CMD_RE | CMD_TE);
    outl(io + R_RCR, RCR_VALUE);
    outw(io + R_CAPR, (uint16_t)(0 - 16));
}

int rtl8139_init(void) {
    ready = 0;
    const pci_dev_t *d = pci_find(0x10EC, 0x8139);
    if (!d) d = pci_find(0x10EC, 0x8138);
    if (!d) return -1;
    dev = *d;

    uint32_t bar0 = pci_read32(d->bus, d->dev, d->fn, 0x10);
    if (!(bar0 & 1)) { vga_print("RTL8139: no I/O port BAR\n"); return -2; }
    io = (uint16_t)(bar0 & 0xFFFC);
    if (!io) { vga_print("RTL8139: I/O BAR unassigned\n"); return -3; }

    /* I/O space and bus mastering on, interrupts off (we poll) */
    uint32_t cmd = pci_read32(d->bus, d->dev, d->fn, 0x04) & 0xFFFF;
    pci_write32(d->bus, d->dev, d->fn, 0x04, cmd | 0x05 | 0x400);

    outb(io + R_CONFIG1, 0x00);                        /* power on */
    outb(io + R_CMD, CMD_RST);                         /* software reset */
    int t;
    for (t = 0; t < 10000 && (inb(io + R_CMD) & CMD_RST); t++) udelay(10);
    if (t >= 10000) { vga_print("RTL8139: reset did not finish\n"); return -4; }

    for (int i = 0; i < 6; i++) mac[i] = inb(io + R_IDR0 + i);
    if (mac[0] == 0xFF && mac[1] == 0xFF && mac[2] == 0xFF) return -5;     /* no card behind the ports */

    uint64_t txp = 0;
    rx_buf = dma_alloc((RX_ALLOC + 4095) / 4096, &rx_phys);
    tx_buf = dma_alloc(TX_COUNT * TX_BUF / 4096, &txp);
    if (!rx_buf || !tx_buf) { vga_print("RTL8139: out of memory\n"); return -6; }
    tx_phys = txp;

    outw(io + R_IMR, 0x0000);                          /* no interrupts */
    rx_start();
    outl(io + R_TCR, TCR_VALUE);
    outw(io + R_ISR, 0xFFFF);
    for (int i = 0; i < TX_COUNT; i++) outl(io + R_TSAD0 + 4 * i, (uint32_t)(tx_phys + (uint64_t)i * TX_BUF));

    tx_cur = 0;
    memset(&stats, 0, sizeof(stats));
    ready = 1;
    return 0;
}

const uint8_t *rtl8139_mac(void) { return mac; }
int rtl8139_link_up(void) { return ready && !(inb(io + R_MSR) & 0x04); }   /* the bit is "no link" */
void rtl8139_get_stats(nic_stats_t *out) { *out = stats; }
int rtl8139_irq_line(void) { return 0; }
uint32_t rtl8139_irq_count(void) { return 0; }
void rtl8139_location(uint8_t *bus, uint8_t *d, uint8_t *fn) { *bus = dev.bus; *d = dev.dev; *fn = dev.fn; }

int rtl8139_send(const void *frame, uint16_t len) {
    if (!ready || len == 0 || len > 1514) { stats.tx_dropped++; return -1; }
    uint32_t slot = tx_cur;
    /* A slot is free once the card has finished with it (OWN set; also set after a reset) */
    for (int i = 0; i < 200000 && !(inl(io + R_TSD0 + 4 * slot) & TSD_OWN); i++) __asm__ volatile("pause");
    if (!(inl(io + R_TSD0 + 4 * slot) & TSD_OWN)) { stats.tx_dropped++; return -1; }

    uint8_t *buf = tx_buf + (size_t)slot * TX_BUF;
    memcpy(buf, frame, len);
    uint16_t out = len;
    if (out < 60) { memset(buf + out, 0, 60 - out); out = 60; }
    __asm__ volatile("mfence" ::: "memory");
    outl(io + R_TSD0 + 4 * slot, out);                 /* writing the size starts the transmission */
    tx_cur = (slot + 1) % TX_COUNT;
    stats.tx_frames++;
    return 0;
}

void rtl8139_poll(void (*handler)(uint8_t *frame, uint16_t len)) {
    if (!ready) return;
    for (int n = 0; n < 32 && !(inb(io + R_CMD) & CMD_BUFE); n++) {
        uint8_t *p = rx_buf + rx_off;
        uint16_t status = (uint16_t)(p[0] | (p[1] << 8));
        uint16_t len = (uint16_t)(p[2] | (p[3] << 8));              /* includes the 4-byte CRC */
        if (!(status & 0x0001) || len < 18 || len > 1522) {         /* error: restart the receiver */
            stats.rx_dropped++;
            outb(io + R_CMD, CMD_TE);
            rx_start();
            return;
        }
        stats.rx_frames++;
        if (handler) handler(p + 4, (uint16_t)(len - 4));
        rx_off = (rx_off + len + 4 + 3) & ~3u;
        rx_off %= RX_RING;
        outw(io + R_CAPR, (uint16_t)(rx_off - 16));
        outw(io + R_ISR, 0xFFFF);
    }
}
