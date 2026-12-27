#ifndef RTL8168_H
#define RTL8168_H

#include <stdint.h>
#include "nic.h"

/* Realtek RTL8168 / RTL8111 / RTL8411 / RTL8118 Gigabit Ethernet and the
 * related RTL8169 / RTL8101 / RTL8102 (PCI 10ec:8168, 8169, 8161, 8136).
 * Memory-mapped, descriptor-ring, polled.
 *
 * EXPERIMENTAL: QEMU cannot emulate this chip, so the driver is checked only
 * against a software model of the descriptor rings (tools/test_rtl8168.c), not
 * against real silicon. It deliberately skips the per-revision tuning that
 * Linux applies and relies on the firmware having brought the PHY up. */
int  rtl8168_init(void);
const uint8_t *rtl8168_mac(void);
int  rtl8168_link_up(void);
int  rtl8168_send(const void *frame, uint16_t len);
void rtl8168_poll(void (*handler)(uint8_t *frame, uint16_t len));
void rtl8168_get_stats(nic_stats_t *out);
int  rtl8168_irq_line(void);
uint32_t rtl8168_irq_count(void);
void rtl8168_location(uint8_t *bus, uint8_t *dev, uint8_t *fn);

#endif
