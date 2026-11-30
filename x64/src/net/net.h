#ifndef NET_H
#define NET_H

#include <stdint.h>

/* Minimal network stack: Ethernet, ARP, IPv4, ICMP echo, UDP, DHCP, DNS, TCP (client) and
 * HTTP/1.1 over the e1000 driver. The NIC raises an interrupt; frames are processed by
 * net_poll() in normal context. Static fallback address = QEMU user networking defaults. */

void net_init(void);                       /* find the NIC; call after pci_init() */
int  net_ready(void);
void net_poll(void);                       /* process received frames and TCP timers */
void net_print_info(void);                 /* the "ifconfig" command */
int  net_ping(const uint8_t ip[4]);        /* 4 echo requests, prints the results */
int  net_parse_ip(const char *s, uint8_t out[4]);
void net_print_ip(const uint8_t ip[4]);
const uint8_t *net_ip(void);               /* our current IPv4 address */

/* Poll the network until cond(arg) is true. Returns 1 = condition met, 0 = timeout
 * (ticks are 10 ms), -1 = interrupted by Ctrl-C. Normal context only. */
int  net_wait(int (*cond)(void *), void *arg, uint32_t ticks);

/* Exposed so it can be tested on the host: handle one received frame (may edit it in place) */
void net_rx_frame(uint8_t *frame, uint16_t len);

#endif
