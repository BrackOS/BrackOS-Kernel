#ifndef NETP_H
#define NETP_H

/* Internal definitions shared by the network stack files (net, udp, dhcp, dns, tcp, http). */

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint8_t ip[4], mask[4], gw[4], dns[4];
    uint8_t mac[6];
    int accept_any;                /* DHCP in progress: accept UDP for any address */
} net_cfg_t;
extern net_cfg_t net_cfg;

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

/* Internet checksum in pieces: sum = net_csum_add(sum, ...) for each part, then net_csum_fold(sum).
 * Every part except the last must have an even length. */
uint32_t net_csum_add(uint32_t sum, const uint8_t *d, size_t n);
uint16_t net_csum_fold(uint32_t sum);
uint16_t net_csum(const uint8_t *d, size_t n);

/* Cheap unpredictable number (timestamp counter, mixed): sequence numbers and port choice */
static inline uint64_t net_rand64(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    uint64_t x = ((uint64_t)hi << 32) | lo;
    x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33;
    return x;
}

/* Sending IPv4. payload is the protocol data (at most 1480 bytes). */
int ip_send_l2(const uint8_t *dst_mac, const uint8_t *src_ip, const uint8_t *dst_ip,
               uint8_t proto, const uint8_t *payload, uint16_t len);
int ip_send_nb(const uint8_t *dst_ip, uint8_t proto, const uint8_t *payload, uint16_t len);   /* never waits; drops (and sends an ARP request) if the next hop is unknown */
int ip_send(const uint8_t *dst_ip, uint8_t proto, const uint8_t *payload, uint16_t len);      /* may wait for ARP: normal context only */
int net_resolve_hop(const uint8_t *dst_ip);       /* make sure the next hop's MAC is known (waits) */
void arp_flush(void);

/* Protocol entry points called from the receive path */
void udp_input(const uint8_t *src_ip, const uint8_t *dst_ip, const uint8_t *udp, uint16_t len);
void tcp_input(const uint8_t *src_ip, const uint8_t *seg, uint16_t len);
void tcp_timers(void);

/* UDP with an explicit MAC and source address (DHCP runs before we have an address) */
int udp_send_l2(const uint8_t *dst_mac, const uint8_t *src_ip, const uint8_t *dst_ip,
                uint16_t sport, uint16_t dport, const void *data, uint16_t len);

#endif
