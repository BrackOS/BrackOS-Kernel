#include "udp.h"
#include "netp.h"
#include "string.h"

#define UDP_MAX_SOCKETS 8
#define UDP_MAX_PAYLOAD 1472

static struct { uint16_t port; udp_handler_t handler; void *ctx; } socks[UDP_MAX_SOCKETS];

int udp_bind(uint16_t port, udp_handler_t handler, void *ctx) {
    if (!port || !handler) return -1;
    for (int i = 0; i < UDP_MAX_SOCKETS; i++)
        if (socks[i].handler && socks[i].port == port) return -1;
    for (int i = 0; i < UDP_MAX_SOCKETS; i++)
        if (!socks[i].handler) { socks[i].port = port; socks[i].handler = handler; socks[i].ctx = ctx; return 0; }
    return -1;
}

void udp_unbind(uint16_t port) {
    for (int i = 0; i < UDP_MAX_SOCKETS; i++)
        if (socks[i].handler && socks[i].port == port) socks[i].handler = 0;
}

uint16_t udp_ephemeral_port(void) {
    static uint16_t counter;
    if (counter == 0) counter = (uint16_t)(net_rand64() & 0x3FFF);
    return (uint16_t)(49152 + (counter++ & 0x3FFF));
}

static uint16_t udp_checksum(const uint8_t *sip, const uint8_t *dip, const uint8_t *udp, uint16_t len) {
    uint32_t s = 0;
    s = net_csum_add(s, sip, 4);
    s = net_csum_add(s, dip, 4);
    s += 17;                              /* protocol */
    s += len;
    s = net_csum_add(s, udp, len);
    uint16_t c = net_csum_fold(s);
    return c ? c : 0xFFFF;                /* 0 means "no checksum" on the wire */
}

static uint16_t build(uint8_t *pkt, const uint8_t *sip, const uint8_t *dip,
                      uint16_t sport, uint16_t dport, const void *data, uint16_t len) {
    uint16_t total = (uint16_t)(8 + len);
    wr16(pkt, sport);
    wr16(pkt + 2, dport);
    wr16(pkt + 4, total);
    wr16(pkt + 6, 0);
    memcpy(pkt + 8, data, len);
    wr16(pkt + 6, udp_checksum(sip, dip, pkt, total));
    return total;
}

int udp_send_l2(const uint8_t *dmac, const uint8_t *sip, const uint8_t *dip,
                uint16_t sport, uint16_t dport, const void *data, uint16_t len) {
    if (len > UDP_MAX_PAYLOAD) return -1;
    uint8_t pkt[8 + UDP_MAX_PAYLOAD];
    uint16_t total = build(pkt, sip, dip, sport, dport, data, len);
    return ip_send_l2(dmac, sip, dip, 17, pkt, total);
}

int udp_send(const uint8_t dip[4], uint16_t sport, uint16_t dport, const void *data, uint16_t len) {
    if (len > UDP_MAX_PAYLOAD) return -1;
    uint8_t pkt[8 + UDP_MAX_PAYLOAD];
    uint16_t total = build(pkt, net_cfg.ip, dip, sport, dport, data, len);
    return ip_send(dip, 17, pkt, total);
}

void udp_input(const uint8_t *sip, const uint8_t *dip, const uint8_t *udp, uint16_t len) {
    if (len < 8) return;
    uint16_t ulen = rd16(udp + 4);
    if (ulen < 8 || ulen > len) return;
    if (rd16(udp + 6) != 0) {                          /* checksum present: verify it */
        uint32_t s = 0;
        s = net_csum_add(s, sip, 4);
        s = net_csum_add(s, dip, 4);
        s += 17;
        s += ulen;
        s = net_csum_add(s, udp, ulen);
        if (net_csum_fold(s) != 0) return;
    }
    uint16_t dport = rd16(udp + 2);
    for (int i = 0; i < UDP_MAX_SOCKETS; i++) {
        if (socks[i].handler && socks[i].port == dport) {
            socks[i].handler(sip, rd16(udp), udp + 8, (uint16_t)(ulen - 8), socks[i].ctx);
            return;
        }
    }
}
