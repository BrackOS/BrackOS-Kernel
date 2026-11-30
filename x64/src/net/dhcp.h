#ifndef DHCP_H
#define DHCP_H

#include <stdint.h>

/* DHCP client: DISCOVER / OFFER / REQUEST / ACK. On success the interface address, mask,
 * gateway and DNS server are set. Leases are not renewed yet. Waits, so normal context only.
 * Returns 0 = configured, -1 = no server answered, -2 = interrupted. */
int dhcp_start(int attempts, uint32_t wait_ticks);

#endif
