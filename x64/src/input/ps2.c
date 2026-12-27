#include "ps2.h"
#include "acpi.h"
#include "io.h"
#include "serial.h"
#include "vga.h"
#include <stdint.h>

#define PS2_DATA   0x60
#define PS2_CMD    0x64          /* status when read, command when written */

#define ST_OUT_FULL 0x01
#define ST_IN_FULL  0x02

static int present = 0;
static int kbd_ok = 0;

/* A port 0x80 access takes about 1 microsecond on PC hardware, whatever the
 * CPU speed: a timing source that needs no timer. */
static void udelay(unsigned us) {
    for (unsigned i = 0; i < us; i++) (void)inb(0x80);
}

/* Laptop keyboard controllers are often emulated by an embedded controller and
 * can be slow, so wait up to ~250 ms like other operating systems do. */
static int wait_in_empty(void) {
    for (int t = 0; t < 25000; t++) {
        if (!(inb(PS2_CMD) & ST_IN_FULL)) return 0;
        udelay(10);
    }
    return -1;
}

static int wait_out_full(void) {
    for (int t = 0; t < 25000; t++) {
        if (inb(PS2_CMD) & ST_OUT_FULL) return 0;
        udelay(10);
    }
    return -1;
}

static int ctl_cmd(uint8_t c) {
    if (wait_in_empty()) return -1;
    outb(PS2_CMD, c);
    return 0;
}

static int ctl_cmd_data(uint8_t c, uint8_t d) {
    if (ctl_cmd(c)) return -1;
    if (wait_in_empty()) return -1;
    outb(PS2_DATA, d);
    return 0;
}

static int ctl_read(uint8_t *out) {
    if (wait_out_full()) return -1;
    *out = inb(PS2_DATA);
    return 0;
}

static void flush(void) {
    for (int i = 0; i < 64; i++) {
        if (!(inb(PS2_CMD) & ST_OUT_FULL)) { udelay(50); if (!(inb(PS2_CMD) & ST_OUT_FULL)) return; }
        (void)inb(PS2_DATA);
    }
}

/* Send a byte to the keyboard and wait for its acknowledge (0xFA). The device
 * may ask for a resend (0xFE). Returns 0 on ACK. */
static int kbd_send(uint8_t b) {
    for (int attempt = 0; attempt < 3; attempt++) {
        if (wait_in_empty()) return -1;
        outb(PS2_DATA, b);
        for (;;) {
            uint8_t r;
            if (ctl_read(&r)) return -1;
            if (r == 0xFA) return 0;
            if (r == 0xFE) break;           /* resend */
            /* anything else is stray data (e.g. a key press): ignore */
        }
    }
    return -1;
}

int ps2_present(void) { return present; }
int ps2_kbd_ok(void)  { return kbd_ok; }

int ps2_init(void) {
    present = 0;
    kbd_ok = 0;

    /* A floating bus reads 0xFF: legacy-free machines have no 8042 at all */
    uint8_t st = inb(PS2_CMD);
    udelay(100);
    if (st == 0xFF && inb(PS2_CMD) == 0xFF) {
        vga_print("PS/2: no 8042 controller (USB-only keyboard?)\n");
        return 0;
    }
    present = 1;

    ctl_cmd(0xAD);                          /* keyboard port off while we work */
    ctl_cmd(0xA7);                          /* mouse port off */
    flush();

    /* Configuration: IRQs off for now, keyboard clock on, scancode translation
     * ON. The key tables in keyboard_tables.h are scancode set 1, which is what
     * the controller produces when it translates the keyboard's set 2. Firmware
     * does not always leave it that way. */
    uint8_t cfg = 0;
    if (ctl_cmd(0x20) || ctl_read(&cfg)) {
        vga_print("PS/2: controller does not answer\n");
        present = 0;
        return 0;
    }
    cfg &= (uint8_t)~(0x01 | 0x02 | 0x10);  /* no IRQ1, no IRQ12, first port clock enabled */
    cfg |= 0x40;                            /* translate set 2 -> set 1 */
    ctl_cmd_data(0x60, cfg);

    /* Interface test of the keyboard port (0 = fine). Some embedded controllers
     * answer oddly, so a failure is reported but does not stop us. */
    uint8_t res = 0;
    int port_ok = (ctl_cmd(0xAB) == 0 && ctl_read(&res) == 0 && res == 0x00);

    ctl_cmd(0xAE);                          /* keyboard port on */
    ctl_cmd(0x20);
    if (ctl_read(&cfg) == 0) {
        cfg |= 0x41;                        /* IRQ1 on, translation on */
        cfg &= (uint8_t)~0x10;
        ctl_cmd_data(0x60, cfg);
    }
    flush();

    /* Keyboard itself: scancode set 2, then start scanning. A keyboard that a
     * firmware left stopped (0xF5) or in set 1 behaves like a fresh one. */
    int ok = (kbd_send(0xF0) == 0 && kbd_send(0x02) == 0);
    int on = (kbd_send(0xF4) == 0);
    kbd_ok = ok && on;
    flush();

    int32_t flags = acpi_iapc_boot_flags();
    vga_print("PS/2: 8042 found, keyboard ");
    vga_print(kbd_ok ? "ready" : "did not answer");
    if (!port_ok) vga_print(" (port test failed)");
    vga_print(flags < 0 ? "" : ((flags & 2) ? " (ACPI: 8042 present)" : " (ACPI says no 8042)"));
    vga_print("\n");
    return 1;
}
