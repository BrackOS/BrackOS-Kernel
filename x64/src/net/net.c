#include "net.h"
#include "netp.h"
#include "udp.h"
#include "tcp.h"
#include "nic.h"
#include "string.h"
#include "vga.h"
#include "serial.h"
#include "timer.h"
#include "input.h"
#include "sched.h"

#define ETH_HDR   14
#define ETYPE_IP  0x0800
#define ETYPE_ARP 0x0806
#define PING_ID   0xB4AC

net_cfg_t net_cfg = {
    {10, 0, 2, 15}, {255, 255, 255, 0}, {10, 0, 2, 2}, {10, 0, 2, 3}, {0}, 0
};
static int ready;
static int in_poll;

#ifdef NET_HOST_TEST
extern void net_host_wait_tick(void);
#define wait_tick() net_host_wait_tick()
#else
static void wait_tick(void) { __asm__ volatile("sti; hlt" : : : "memory"); }
#endif

/* ---- Checksums ---- */

uint32_t net_csum_add(uint32_t sum, const uint8_t *d, size_t n) {
    for (size_t i = 0; i + 1 < n; i += 2) sum += (uint32_t)((d[i] << 8) | d[i + 1]);
    if (n & 1) sum += (uint32_t)d[n - 1] << 8;
    return sum;
}
uint16_t net_csum_fold(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}
uint16_t net_csum(const uint8_t *d, size_t n) { return net_csum_fold(net_csum_add(0, d, n)); }

static int ip_eq(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 4) == 0; }

/* ---- Waiting ---- */

int net_wait(int (*cond)(void *), void *arg, uint32_t ticks) {
    uint64_t deadline = timer_get_ticks() + ticks;
    for (;;) {
        net_poll();
        if (cond(arg)) return 1;
        if (input_take_interrupt()) return -1;
        if (timer_get_ticks() >= deadline) return 0;
        wait_tick();                       /* sleeps until the NIC or the timer interrupts */
    }
}

/* ---- ARP ---- */

typedef struct { uint8_t ip[4]; uint8_t mac[6]; uint8_t valid; } arp_ent_t;
static arp_ent_t arp_cache[8];
static int arp_next;

void arp_flush(void) { memset(arp_cache, 0, sizeof(arp_cache)); arp_next = 0; }

static void arp_learn(const uint8_t *ip, const uint8_t *mac) {
    for (int i = 0; i < 8; i++)
        if (arp_cache[i].valid && ip_eq(arp_cache[i].ip, ip)) { memcpy(arp_cache[i].mac, mac, 6); return; }
    arp_ent_t *e = &arp_cache[arp_next];
    arp_next = (arp_next + 1) % 8;
    memcpy(e->ip, ip, 4);
    memcpy(e->mac, mac, 6);
    e->valid = 1;
}

static const uint8_t *arp_lookup(const uint8_t *ip) {
    for (int i = 0; i < 8; i++)
        if (arp_cache[i].valid && ip_eq(arp_cache[i].ip, ip)) return arp_cache[i].mac;
    return 0;
}

static void arp_send(uint16_t oper, const uint8_t *dst_mac, const uint8_t *tha, const uint8_t *tpa) {
    uint8_t f[60];
    memset(f, 0, sizeof(f));
    memcpy(f, dst_mac, 6);
    memcpy(f + 6, net_cfg.mac, 6);
    wr16(f + 12, ETYPE_ARP);
    wr16(f + 14, 1);                 /* Ethernet */
    wr16(f + 16, ETYPE_IP);
    f[18] = 6; f[19] = 4;
    wr16(f + 20, oper);
    memcpy(f + 22, net_cfg.mac, 6);  /* sender hardware address */
    memcpy(f + 28, net_cfg.ip, 4);   /* sender protocol address */
    memcpy(f + 32, tha, 6);
    memcpy(f + 38, tpa, 4);
    nic_send(f, 60);
}

static void arp_request(const uint8_t *ip) {
    static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    static const uint8_t zero[6] = {0};
    arp_send(1, bcast, zero, ip);
}

static int arp_have(void *ip) { return arp_lookup((const uint8_t *)ip) != 0; }

static int arp_resolve(const uint8_t *ip, uint8_t out[6]) {
    for (int attempt = 0; attempt < 3; attempt++) {
        const uint8_t *m = arp_lookup(ip);
        if (m) { memcpy(out, m, 6); return 0; }
        arp_request(ip);
        int r = net_wait(arp_have, (void *)ip, 50);
        if (r < 0) return -1;
        m = arp_lookup(ip);
        if (m) { memcpy(out, m, 6); return 0; }
    }
    return -1;
}

/* ---- IPv4 send ---- */

static int on_link(const uint8_t *ip) {
    for (int i = 0; i < 4; i++) if ((ip[i] & net_cfg.mask[i]) != (net_cfg.ip[i] & net_cfg.mask[i])) return 0;
    return 1;
}
static const uint8_t *next_hop(const uint8_t *dst) { return on_link(dst) ? dst : net_cfg.gw; }

int ip_send_l2(const uint8_t *dmac, const uint8_t *sip, const uint8_t *dip,
               uint8_t proto, const uint8_t *pl, uint16_t len) {
    static uint16_t ident = 1;
    if (len > 1480) return -1;
    uint8_t f[ETH_HDR + 20 + 1480];
    memcpy(f, dmac, 6);
    memcpy(f + 6, net_cfg.mac, 6);
    wr16(f + 12, ETYPE_IP);
    uint8_t *ip = f + ETH_HDR;
    ip[0] = 0x45;
    ip[1] = 0;
    wr16(ip + 2, (uint16_t)(20 + len));
    wr16(ip + 4, ident++);
    wr16(ip + 6, 0x4000);                     /* don't fragment */
    ip[8] = 64;
    ip[9] = proto;
    wr16(ip + 10, 0);
    memcpy(ip + 12, sip, 4);
    memcpy(ip + 16, dip, 4);
    wr16(ip + 10, net_csum(ip, 20));
    memcpy(ip + 20, pl, len);
    return nic_send(f, (uint16_t)(ETH_HDR + 20 + len));
}

int ip_send_nb(const uint8_t *dip, uint8_t proto, const uint8_t *pl, uint16_t len) {
    const uint8_t *hop = next_hop(dip);
    const uint8_t *mac = arp_lookup(hop);
    if (!mac) { arp_request(hop); return -1; }
    return ip_send_l2(mac, net_cfg.ip, dip, proto, pl, len);
}

int net_resolve_hop(const uint8_t *dip) {
    uint8_t m[6];
    return arp_resolve(next_hop(dip), m);
}

int ip_send(const uint8_t *dip, uint8_t proto, const uint8_t *pl, uint16_t len) {
    if (net_resolve_hop(dip) != 0) return -1;
    return ip_send_nb(dip, proto, pl, len);
}

/* ---- Receive path ---- */

static struct { int active, got; uint16_t seq; uint32_t t0, ticks; uint8_t ttl; uint16_t bytes; } ping_state;

static void handle_arp(uint8_t *f, uint16_t len) {
    if (len < 42) return;
    if (rd16(f + 14) != 1 || rd16(f + 16) != ETYPE_IP || f[18] != 6 || f[19] != 4) return;
    uint16_t oper = rd16(f + 20);
    const uint8_t *sha = f + 22, *spa = f + 28, *tpa = f + 38;
    if (!ip_eq(tpa, net_cfg.ip)) return;                  /* not about us */
    arp_learn(spa, sha);
    if (oper == 1) arp_send(2, sha, sha, spa);            /* "who has my address?" -> answer */
}

static void handle_icmp(uint8_t *f, unsigned ihl, unsigned tot) {
    uint8_t *icmp = f + ETH_HDR + ihl;
    unsigned plen = tot - ihl;
    if (plen < 8 || net_csum(icmp, plen) != 0) return;

    if (icmp[0] == 8) {                                   /* echo request: answer in place */
        uint8_t tmp[4];
        memcpy(f, f + 6, 6);                              /* back to whoever sent it */
        memcpy(f + 6, net_cfg.mac, 6);
        memcpy(tmp, f + 26, 4);
        memcpy(f + 26, f + 30, 4);
        memcpy(f + 30, tmp, 4);
        f[22] = 64;                                       /* fresh TTL */
        wr16(f + 24, 0);
        wr16(f + 24, net_csum(f + ETH_HDR, ihl));
        icmp[0] = 0;                                      /* echo reply */
        wr16(icmp + 2, 0);
        wr16(icmp + 2, net_csum(icmp, plen));
        nic_send(f, (uint16_t)(ETH_HDR + tot));
    } else if (icmp[0] == 0) {                            /* echo reply: is it for our ping? */
        if (ping_state.active && !ping_state.got &&
            rd16(icmp + 4) == PING_ID && rd16(icmp + 6) == ping_state.seq) {
            ping_state.ticks = (uint32_t)(timer_get_ticks() - ping_state.t0);
            ping_state.ttl = f[22];
            ping_state.bytes = (uint16_t)(plen - 8);
            ping_state.got = 1;
        }
    }
}

static void handle_ip(uint8_t *f, uint16_t len) {
    static const uint8_t bcast[4] = {255, 255, 255, 255};
    if (len < ETH_HDR + 20) return;
    if ((f[14] >> 4) != 4) return;
    unsigned ihl = (unsigned)(f[14] & 15) * 4;
    unsigned tot = rd16(f + 16);
    if (ihl < 20 || tot < ihl || ETH_HDR + tot > len) return;
    if (net_csum(f + ETH_HDR, ihl) != 0) return;          /* damaged header */
    if (rd16(f + 20) & 0x3FFF) return;                    /* fragments: not supported */

    int unicast = ip_eq(f + 30, net_cfg.ip);
    uint8_t proto = f[23];
    uint8_t *payload = f + ETH_HDR + ihl;
    uint16_t plen = (uint16_t)(tot - ihl);

    if (proto == 17) {                                    /* UDP also arrives by broadcast (DHCP) */
        if (unicast || ip_eq(f + 30, bcast) || net_cfg.accept_any) udp_input(f + 26, f + 30, payload, plen);
    } else if (unicast) {
        if (proto == 1) handle_icmp(f, ihl, tot);
        else if (proto == 6) tcp_input(f + 26, payload, plen);
    }
}

void net_rx_frame(uint8_t *f, uint16_t len) {
    if (len < ETH_HDR) return;
    uint16_t type = rd16(f + 12);
    if (type == ETYPE_ARP) handle_arp(f, len);
    else if (type == ETYPE_IP) handle_ip(f, len);
}

void net_poll(void) {
    if (!ready || in_poll) return;
    in_poll = 1;
    nic_poll(net_rx_frame);
    tcp_timers();
    in_poll = 0;
}

/* ---- Printing ---- */

static void put_hex2(uint8_t v) {
    char s[3] = { "0123456789abcdef"[v >> 4], "0123456789abcdef"[v & 15], 0 };
    vga_print(s);
}
void net_print_ip(const uint8_t ip[4]) {
    for (int i = 0; i < 4; i++) { if (i) vga_print("."); vga_print_int(ip[i]); }
}
static void print_mac(const uint8_t *m) {
    for (int i = 0; i < 6; i++) { if (i) vga_print(":"); put_hex2(m[i]); }
}

int net_parse_ip(const char *s, uint8_t out[4]) {
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9') return -1;
        unsigned v = 0;
        while (*s >= '0' && *s <= '9') { v = v * 10 + (unsigned)(*s - '0'); if (v > 255) return -1; s++; }
        out[i] = (uint8_t)v;
        if (i < 3) { if (*s != '.') return -1; s++; }
    }
    return *s == 0 || *s == ' ' ? 0 : -1;
}

/* ---- Init and info ---- */

void net_init(void) {
    int r = nic_init();
    if (r != 0) {
        serial_print("net: no usable network card\n");
        return;
    }
    memcpy(net_cfg.mac, nic_mac(), 6);
    ready = 1;
    sched_idle_hook = net_poll;       /* process frames whenever the CPU wakes up idle ... */
    input_idle_hook = net_poll;       /* ... or while the shell waits for a key */
    serial_print("net: card ready\n");
}

int net_ready(void) { return ready; }
const uint8_t *net_ip(void) { return net_cfg.ip; }

void net_print_info(void) {
    if (!ready) { vga_print("No network interface (in QEMU add: -nic user,model=e1000 or model=rtl8139)\n"); return; }
    uint8_t b, d, f;
    nic_location(&b, &d, &f);
    nic_stats_t st;
    nic_get_stats(&st);
    vga_print("eth0: "); vga_print(nic_name()); vga_print(" at PCI ");
    put_hex2(b); vga_print(":"); put_hex2(d); vga_print("."); vga_print_int(f);
    vga_print(nic_link_up() ? "  link up" : "  link DOWN");
    if (nic_irq_line()) { vga_print("  irq "); vga_print_int(nic_irq_line()); vga_print(" ("); vga_print_int((int)nic_irq_count()); vga_print(" taken)\n"); }
    else vga_print("  polled\n");
    vga_print("  MAC:     "); print_mac(net_cfg.mac); vga_print("\n");
    vga_print("  IP:      "); net_print_ip(net_cfg.ip);
    vga_print("  mask "); net_print_ip(net_cfg.mask);
    vga_print("  gateway "); net_print_ip(net_cfg.gw); vga_print("\n");
    vga_print("  DNS:     "); net_print_ip(net_cfg.dns); vga_print("\n");
    vga_print("  Frames:  rx "); vga_print_int((int)st.rx_frames);
    vga_print(", tx "); vga_print_int((int)st.tx_frames);
    vga_print(", dropped rx "); vga_print_int((int)st.rx_dropped);
    vga_print(" / tx "); vga_print_int((int)st.tx_dropped); vga_print("\n");
}

/* ---- Ping ---- */

static int ping_got(void *unused) { (void)unused; return ping_state.got; }
static int never(void *unused) { (void)unused; return 0; }

int net_ping(const uint8_t ip[4]) {
    if (!ready) { vga_print("No network interface\n"); return -1; }
    if (net_resolve_hop(ip) != 0) {
        vga_print("No ARP reply from "); net_print_ip(on_link(ip) ? ip : net_cfg.gw); vga_print("\n");
        return -1;
    }

    vga_print("PING "); net_print_ip(ip); vga_print(" (Ctrl-C stops)\n");
    int received = 0, sent = 0;
    for (uint16_t seq = 1; seq <= 4; seq++) {
        uint8_t icmp[8 + 32];
        memset(icmp, 0, sizeof(icmp));
        icmp[0] = 8;                                       /* echo request */
        wr16(icmp + 4, PING_ID);
        wr16(icmp + 6, seq);
        for (int i = 0; i < 32; i++) icmp[8 + i] = (uint8_t)('a' + (i % 23));
        wr16(icmp + 2, net_csum(icmp, sizeof(icmp)));

        ping_state.seq = seq;
        ping_state.got = 0;
        ping_state.t0 = (uint32_t)timer_get_ticks();
        ping_state.active = 1;
        sent++;
        if (ip_send_nb(ip, 1, icmp, sizeof(icmp)) != 0) { vga_print("send failed\n"); ping_state.active = 0; continue; }

        int r = net_wait(ping_got, 0, 200);
        if (r < 0) { ping_state.active = 0; vga_print("^C\n"); break; }
        if (ping_state.got) {
            received++;
            vga_print("Reply from "); net_print_ip(ip);
            vga_print(": bytes="); vga_print_int(ping_state.bytes);
            if (ping_state.ticks == 0) vga_print(" time<10ms");
            else { vga_print(" time="); vga_print_int((int)(ping_state.ticks * 10)); vga_print("ms"); }
            vga_print(" ttl="); vga_print_int(ping_state.ttl); vga_print("\n");
            ping_state.active = 0;
            if (seq < 4 && net_wait(never, 0, 100) < 0) { vga_print("^C\n"); break; }
        } else {
            ping_state.active = 0;
            vga_print("Request timed out\n");
        }
    }
    ping_state.active = 0;
    vga_print_int(sent); vga_print(" sent, "); vga_print_int(received); vga_print(" received\n");
    return received > 0 ? 0 : -1;
}
