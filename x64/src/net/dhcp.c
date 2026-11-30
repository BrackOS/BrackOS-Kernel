#include "dhcp.h"
#include "net.h"
#include "netp.h"
#include "udp.h"
#include "string.h"
#include "timer.h"

#define BOOTP_LEN   300
#define MAGIC       0x63825363u
#define DHCP_DISCOVER 1
#define DHCP_OFFER    2
#define DHCP_REQUEST  3
#define DHCP_ACK      5
#define DHCP_NAK      6

static struct {
    uint32_t xid;
    int state;                                   /* 1 = waiting for offer, 2 = waiting for ack */
    int got_offer, got_ack, got_nak;
    uint8_t yiaddr[4], server[4], mask[4], router[4], dns[4];
    int has_mask, has_router, has_dns;
} d;

static int cond_offer(void *a) { (void)a; return d.got_offer; }
static int cond_ack(void *a)   { (void)a; return d.got_ack || d.got_nak; }

static void on_reply(const uint8_t *src_ip, uint16_t sport, const uint8_t *p, uint16_t len, void *ctx) {
    (void)src_ip; (void)ctx;
    if (sport != 67 || len < 241) return;
    if (p[0] != 2 || rd32(p + 4) != d.xid) return;              /* BOOTREPLY for our transaction */
    if (memcmp(p + 28, net_cfg.mac, 6) != 0) return;
    if (rd32(p + 236) != MAGIC) return;

    int type = 0;
    uint8_t mask[4], router[4], dns[4], server[4];
    int has_mask = 0, has_router = 0, has_dns = 0, has_server = 0;
    for (uint16_t i = 240; i < len;) {
        uint8_t code = p[i++];
        if (code == 0) continue;
        if (code == 255) break;
        if (i >= len) break;
        uint8_t l = p[i++];
        if (i + l > len) break;
        switch (code) {
            case 53: if (l >= 1) type = p[i]; break;
            case 1:  if (l >= 4) { memcpy(mask, p + i, 4); has_mask = 1; } break;
            case 3:  if (l >= 4) { memcpy(router, p + i, 4); has_router = 1; } break;
            case 6:  if (l >= 4) { memcpy(dns, p + i, 4); has_dns = 1; } break;
            case 54: if (l >= 4) { memcpy(server, p + i, 4); has_server = 1; } break;
        }
        i = (uint16_t)(i + l);
    }

    int store = (type == DHCP_OFFER && d.state == 1 && !d.got_offer) ||
                (type == DHCP_ACK && d.state == 2 && !d.got_ack);
    if (store) {
        memcpy(d.yiaddr, p + 16, 4);
        if (has_server) memcpy(d.server, server, 4); else memcpy(d.server, src_ip, 4);
        if (has_mask) { memcpy(d.mask, mask, 4); d.has_mask = 1; }
        if (has_router) { memcpy(d.router, router, 4); d.has_router = 1; }
        if (has_dns) { memcpy(d.dns, dns, 4); d.has_dns = 1; }
        if (type == DHCP_OFFER) d.got_offer = 1; else d.got_ack = 1;
    } else if (type == DHCP_NAK && d.state == 2) {
        d.got_nak = 1;
    }
}

static void send_msg(int type) {
    static const uint8_t bmac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    static const uint8_t any[4] = {0, 0, 0, 0}, bip[4] = {255, 255, 255, 255};
    uint8_t m[BOOTP_LEN];
    memset(m, 0, sizeof(m));
    m[0] = 1; m[1] = 1; m[2] = 6;                 /* BOOTREQUEST, Ethernet, 6-byte hardware address */
    wr32(m + 4, d.xid);
    wr16(m + 10, 0x8000);                         /* ask for a broadcast reply: we have no address yet */
    memcpy(m + 28, net_cfg.mac, 6);
    wr32(m + 236, MAGIC);
    int o = 240;
    m[o++] = 53; m[o++] = 1; m[o++] = (uint8_t)type;
    m[o++] = 61; m[o++] = 7; m[o++] = 1; memcpy(m + o, net_cfg.mac, 6); o += 6;       /* client id */
    m[o++] = 12; m[o++] = 7; memcpy(m + o, "brackos", 7); o += 7;                      /* host name */
    if (type == DHCP_REQUEST) {
        m[o++] = 50; m[o++] = 4; memcpy(m + o, d.yiaddr, 4); o += 4;                  /* requested address */
        m[o++] = 54; m[o++] = 4; memcpy(m + o, d.server, 4); o += 4;                  /* chosen server */
    }
    m[o++] = 55; m[o++] = 3; m[o++] = 1; m[o++] = 3; m[o++] = 6;                       /* want mask, router, DNS */
    m[o++] = 255;
    udp_send_l2(bmac, any, bip, 68, 67, m, BOOTP_LEN);
}

int dhcp_start(int attempts, uint32_t wait_ticks) {
    if (udp_bind(68, on_reply, 0) != 0) return -1;
    net_cfg.accept_any = 1;                       /* offers may be addressed to an IP we do not have yet */
    int result = -1;
    for (int a = 0; a < attempts && result == -1; a++) {
        memset(&d, 0, sizeof(d));
        d.xid = (uint32_t)net_rand64();
        d.state = 1;
        send_msg(DHCP_DISCOVER);
        int r = net_wait(cond_offer, 0, wait_ticks);
        if (r < 0) { result = -2; break; }
        if (!d.got_offer) continue;

        d.state = 2;
        send_msg(DHCP_REQUEST);
        r = net_wait(cond_ack, 0, wait_ticks);
        if (r < 0) { result = -2; break; }
        if (!d.got_ack) continue;

        memcpy(net_cfg.ip, d.yiaddr, 4);
        if (d.has_mask) memcpy(net_cfg.mask, d.mask, 4);
        else { net_cfg.mask[0] = 255; net_cfg.mask[1] = 255; net_cfg.mask[2] = 255; net_cfg.mask[3] = 0; }
        if (d.has_router) memcpy(net_cfg.gw, d.router, 4);
        if (d.has_dns) memcpy(net_cfg.dns, d.dns, 4);
        else if (d.has_router) memcpy(net_cfg.dns, d.router, 4);
        arp_flush();
        result = 0;
    }
    net_cfg.accept_any = 0;
    udp_unbind(68);
    return result;
}
