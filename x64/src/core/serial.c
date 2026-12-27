#include "serial.h"
#include "io.h"

#define COM1 0x3F8

static int serial_ready = 0;

/* Everything printed to the console passes through serial_putc, so it also
 * lands in this ring buffer. The `dmesg` command shows it after the screen has
 * scrolled or the desktop has covered it. */
#define KLOG_SIZE 32768
static char klog_buf[KLOG_SIZE];
static size_t klog_head, klog_len;
static int klog_on = 1;

static void klog_put(char c) {
    if (!klog_on) return;
    if (c == '\b') {                                   /* erase the last character of this line */
        if (klog_len > 0) {
            size_t prev = (klog_head + KLOG_SIZE - 1) % KLOG_SIZE;
            if (klog_buf[prev] != '\n') { klog_head = prev; klog_len--; }
        }
        return;
    }
    if (c == '\r' || (unsigned char)c > 0x7E || ((unsigned char)c < 0x20 && c != '\n' && c != '\t')) return;
    klog_buf[klog_head] = c;
    klog_head = (klog_head + 1) % KLOG_SIZE;
    if (klog_len < KLOG_SIZE) klog_len++;
}

void klog_enable(int on) { klog_on = on; }

size_t klog_snapshot(char *dst, size_t max) {
    if (max == 0) return 0;
    size_t n = klog_len < max - 1 ? klog_len : max - 1;
    size_t start = (klog_head + KLOG_SIZE - n) % KLOG_SIZE;
    for (size_t i = 0; i < n; i++) dst[i] = klog_buf[(start + i) % KLOG_SIZE];
    dst[n] = 0;
    return n;
}

void serial_init(void) {
    outb(COM1 + 1, 0x00);   /* no interrupts */
    outb(COM1 + 3, 0x80);   /* DLAB on */
    outb(COM1 + 0, 0x01);   /* divisor 1 = 115200 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);   /* 8 bits, no parity, 1 stop */
    outb(COM1 + 2, 0xC7);   /* enable and clear FIFOs */
    outb(COM1 + 4, 0x1E);   /* loopback self-test */
    outb(COM1 + 0, 0xAE);
    if (inb(COM1 + 0) != 0xAE) {
        serial_ready = 0;   /* no UART present */
        return;
    }
    outb(COM1 + 4, 0x0F);   /* normal operation */
    serial_ready = 1;
}

void serial_putc(char c) {
    klog_put(c);
    if (!serial_ready) return;
    if (c == '\n') serial_putc('\r');
    for (int t = 100000; t > 0; t--) {
        if (inb(COM1 + 5) & 0x20) break;   /* transmit buffer empty */
    }
    outb(COM1, (uint8_t)c);
}

void serial_print(const char *s) {
    while (*s) serial_putc(*s++);
}
