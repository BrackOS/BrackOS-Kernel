#ifndef E1000_H
#define E1000_H

#include <stdint.h>

/* Intel PRO/1000 (82540/82545 family - what QEMU's "-device e1000" emulates).
 * Polled: no interrupts yet. Frames are raw Ethernet without the CRC. */

typedef struct {
    uint32_t rx_frames, tx_frames, rx_dropped, tx_dropped;
} e1000_stats_t;

int  e1000_init(void);                         /* 0 = ready, negative = no usable NIC */
int  e1000_present(void);
const uint8_t *e1000_mac(void);
int  e1000_link_up(void);
int  e1000_send(const void *frame, uint16_t len);       /* 0 = queued, -1 = ring full / bad size */
void e1000_poll(void (*handler)(uint8_t *frame, uint16_t len));
void e1000_get_stats(e1000_stats_t *out);
int  e1000_irq_line(void);                   /* 0 = polled, else the PCI interrupt line in use */
uint32_t e1000_irq_count(void);              /* interrupts taken so far */
void e1000_location(uint8_t *bus, uint8_t *dev, uint8_t *fn);

#endif
