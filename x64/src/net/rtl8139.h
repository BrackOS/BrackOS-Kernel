#ifndef RTL8139_H
#define RTL8139_H

#include <stdint.h>
#include "nic.h"

/* Realtek RTL8139 Fast Ethernet (PCI 10ec:8139), also what QEMU's
 * "-nic user,model=rtl8139" emulates. I/O-port driver, polled. */
int  rtl8139_init(void);
const uint8_t *rtl8139_mac(void);
int  rtl8139_link_up(void);
int  rtl8139_send(const void *frame, uint16_t len);
void rtl8139_poll(void (*handler)(uint8_t *frame, uint16_t len));
void rtl8139_get_stats(nic_stats_t *out);
int  rtl8139_irq_line(void);
uint32_t rtl8139_irq_count(void);
void rtl8139_location(uint8_t *bus, uint8_t *dev, uint8_t *fn);

#endif
