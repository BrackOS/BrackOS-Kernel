/* Host-side test for src/net/rtl8168.c.
 *
 * The driver is compiled unmodified (with RTL_HOST_TEST, which swaps register
 * and DMA access for the functions below) against a small software model of
 * the chip: reset, the descriptor rings, TX-poll, and frame reception. This
 * checks the driver's ring logic - wrap-around, ownership, padding, error
 * handling - not compatibility with real silicon.
 *
 *   make test-nic
 */
#define RTL_HOST_TEST 1
#include "../src/net/rtl8168.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- the modelled chip ---------------- */
static uint8_t regs_mem[256];
static int tx_stalled;                    /* model never finishes transmitting */
static uint32_t dev_tx_idx, dev_rx_idx;

static uint8_t  captured[64][2048];
static int      captured_len[64];
static int      ncaptured;

uint8_t  rtl_r8(uint32_t o)  { return regs_mem[o]; }
uint16_t rtl_r16(uint32_t o) { uint16_t v; memcpy(&v, regs_mem + o, 2); return v; }
uint32_t rtl_r32(uint32_t o) { uint32_t v; memcpy(&v, regs_mem + o, 4); return v; }
void rtl_w16(uint32_t o, uint16_t v) { memcpy(regs_mem + o, &v, 2); }
void rtl_w32(uint32_t o, uint32_t v) { memcpy(regs_mem + o, &v, 4); }

static desc_t *ring_at(uint32_t lo_off, uint32_t hi_off) {
    uint64_t a = (uint64_t)rtl_r32(lo_off) | ((uint64_t)rtl_r32(hi_off) << 32);
    return (desc_t *)(uintptr_t)a;
}

static void device_process_tx(void) {
    desc_t *ring = ring_at(R_TNPDS, R_TNPDS + 4);
    for (int guard = 0; guard < TX_COUNT; guard++) {
        desc_t *d = &ring[dev_tx_idx];
        if (!(d->opts1 & DESC_OWN)) break;
        if (tx_stalled) return;
        uint64_t a = (uint64_t)d->addr_lo | ((uint64_t)d->addr_hi << 32);
        int len = d->opts1 & LEN_MASK;
        if (ncaptured < 64) { memcpy(captured[ncaptured], (void *)(uintptr_t)a, len); captured_len[ncaptured++] = len; }
        int last = (d->opts1 & DESC_EOR) != 0;
        d->opts1 &= ~DESC_OWN;
        dev_tx_idx = last ? 0 : dev_tx_idx + 1;
    }
}

void rtl_w8(uint32_t o, uint8_t v) {
    if (o == R_CHIPCMD) { regs_mem[o] = v & ~CMD_RESET; return; }          /* reset completes at once */
    if (o == R_TXPOLL)  { device_process_tx(); return; }
    regs_mem[o] = v;
}

/* the chip receives a frame: needs an owned descriptor; appends the CRC */
static int device_receive(const uint8_t *frame, int len, uint32_t extra_flags) {
    desc_t *ring = ring_at(R_RDSAR, R_RDSAR + 4);
    desc_t *d = &ring[dev_rx_idx];
    if (!(d->opts1 & DESC_OWN)) return -1;                                 /* ring full: frame lost */
    uint64_t a = (uint64_t)d->addr_lo | ((uint64_t)d->addr_hi << 32);
    memcpy((void *)(uintptr_t)a, frame, len);
    memset((uint8_t *)(uintptr_t)a + len, 0xCC, 4);                        /* "CRC" */
    int eor = (d->opts1 & DESC_EOR) != 0;
    d->opts1 = (eor ? DESC_EOR : 0) | DESC_FS | DESC_LS | extra_flags | (uint32_t)(len + 4);   /* OWN cleared */
    dev_rx_idx = eor ? 0 : dev_rx_idx + 1;
    return 0;
}

void *rtl_dma_alloc(uint32_t frames, uint64_t *phys) {
    void *p = aligned_alloc(4096, (size_t)frames * 4096);
    memset(p, 0, (size_t)frames * 4096);
    *phys = (uint64_t)(uintptr_t)p;
    return p;
}
int  rtl_map_registers(void) {
    static const uint8_t m[6] = { 0x00, 0xE0, 0x4C, 0x68, 0x01, 0x23 };
    memcpy(regs_mem + R_IDR0, m, 6);
    regs_mem[R_PHYSTATUS] = PHYST_LINK;
    return 0;
}
void rtl_udelay(unsigned us) { (void)us; }
void rtl_print(const char *s) { fputs(s, stdout); }

/* ---------------- the tests ---------------- */
static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static int got_frames, got_bad;
static uint8_t expect[2048];
static int expect_len;
static void on_frame(uint8_t *f, uint16_t len) {
    got_frames++;
    if (len != expect_len || memcmp(f, expect, len) != 0) got_bad++;
}

static void make_frame(uint8_t *buf, int len, int seed) {
    for (int i = 0; i < len; i++) buf[i] = (uint8_t)(seed * 31 + i * 7 + (i >> 8));
}

int main(void) {
    printf("RTL8168 driver host test\n");

    printf("init:\n");
    CHECK(rtl8168_init() == 0, "init failed");
    CHECK(rtl8168_mac()[1] == 0xE0 && rtl8168_mac()[5] == 0x23, "MAC not read from IDR0..5");
    CHECK(rtl8168_link_up(), "link should be up");
    CHECK(regs_mem[R_CHIPCMD] == (CMD_RXEN | CMD_TXEN), "RX/TX not enabled (ChipCmd=%02x)", regs_mem[R_CHIPCMD]);
    CHECK(rtl_r16(R_INTRMASK) == 0, "interrupts should be masked");
    CHECK(regs_mem[R_CFG9346] == 0x00, "config registers left unlocked");
    desc_t *rxr = ring_at(R_RDSAR, R_RDSAR + 4), *txr = ring_at(R_TNPDS, R_TNPDS + 4);
    CHECK(((uintptr_t)rxr & 0xFF) == 0 && ((uintptr_t)txr & 0xFF) == 0, "rings not 256-byte aligned");
    CHECK(rxr[RX_COUNT - 1].opts1 & DESC_EOR, "RX ring has no end-of-ring flag");
    CHECK(txr[TX_COUNT - 1].opts1 & DESC_EOR, "TX ring has no end-of-ring flag");
    int rx_owned = 0; for (int i = 0; i < RX_COUNT; i++) rx_owned += (rxr[i].opts1 & DESC_OWN) != 0;
    CHECK(rx_owned == RX_COUNT, "only %d of %d RX descriptors handed to the chip", rx_owned, RX_COUNT);

    printf("transmit (50 frames, wraps the %d-entry ring):\n", TX_COUNT);
    int bad_tx = 0;
    static const int sizes[] = { 14, 20, 59, 60, 61, 128, 576, 1000, 1500, 1514 };
    for (int i = 0; i < 50; i++) {
        uint8_t f[1514]; int len = sizes[i % 10];
        make_frame(f, len, i);
        if (rtl8168_send(f, (uint16_t)len) != 0) { bad_tx++; continue; }
        int want = len < 60 ? 60 : len;
        if (captured_len[i] != want || memcmp(captured[i], f, len) != 0) bad_tx++;
        else for (int j = len; j < want; j++) if (captured[i][j]) { bad_tx++; break; }   /* padding must be zero */
    }
    CHECK(bad_tx == 0, "%d frames sent wrongly", bad_tx);
    CHECK(ncaptured == 50, "chip saw %d frames, expected 50", ncaptured);
    nic_stats_t st; rtl8168_get_stats(&st);
    CHECK(st.tx_frames == 50, "tx counter %u", st.tx_frames);
    uint8_t big[2000] = {0};
    CHECK(rtl8168_send(big, 1515) == -1 && rtl8168_send(big, 0) == -1, "oversize/empty frames must be refused");

    printf("receive (100 frames, wraps the %d-entry ring):\n", RX_COUNT);
    got_frames = got_bad = 0;
    for (int i = 0; i < 100; i++) {
        int len = 60 + (i * 53) % 1455;
        make_frame(expect, len, 100 + i); expect_len = len;
        if (device_receive(expect, len, 0) != 0) { printf("  FAIL: chip found no free descriptor at frame %d\n", i); failures++; break; }
        rtl8168_poll(on_frame);
    }
    CHECK(got_frames == 100 && got_bad == 0, "delivered %d/100, %d corrupted", got_frames, got_bad);

    printf("a burst larger than the ring:\n");
    got_frames = 0;
    int injected = 0;
    for (int i = 0; i < RX_COUNT + 5; i++) if (device_receive((uint8_t[64]){0}, 64, 0) == 0) injected++;
    expect_len = 64; memset(expect, 0, 64);
    rtl8168_poll(on_frame);
    CHECK(injected == RX_COUNT, "chip accepted %d frames into a %d-entry ring", injected, RX_COUNT);
    CHECK(got_frames == RX_COUNT, "driver delivered %d of %d", got_frames, injected);
    rtl8168_get_stats(&st);
    CHECK(st.rx_dropped == 0, "unexpected drops");

    printf("error frame:\n");
    got_frames = 0;
    uint32_t drops_before = st.rx_dropped;
    expect_len = 80; make_frame(expect, 80, 7);
    device_receive(expect, 80, RX_RES);
    rtl8168_poll(on_frame);
    rtl8168_get_stats(&st);
    CHECK(got_frames == 0 && st.rx_dropped == drops_before + 1, "frame with RES flag must be dropped and counted");
    device_receive(expect, 80, 0);
    rtl8168_poll(on_frame);
    CHECK(got_frames == 1, "ring must keep working after an error frame");

    printf("transmit ring stalled:\n");
    tx_stalled = 1;
    int ok = 0, refused = 0;
    for (int i = 0; i < TX_COUNT + 3; i++) { uint8_t f[64] = {0}; if (rtl8168_send(f, 64) == 0) ok++; else refused++; }
    CHECK(ok == TX_COUNT && refused == 3, "accepted %d, refused %d (expected %d / 3)", ok, refused, TX_COUNT);
    tx_stalled = 0;

    printf(failures ? "\n%d FAILED\n" : "\nall tests passed\n", failures);
    return failures ? 1 : 0;
}
