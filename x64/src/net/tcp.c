#include "tcp.h"
#include "net.h"
#include "netp.h"
#include "string.h"
#include "timer.h"

#define TCP_MAX_CONN   4
#define RXBUF          16384
#define TXBUF          16384
#define MSS_MAX        1460
#define SND_CAP        (8 * MSS_MAX)
#define RTO_INIT       100          /* 1 s (ticks are 10 ms) */
#define RTO_MAX        800
#define MAX_RETRIES    7
#define TIME_WAIT_TICKS 200

#define F_FIN 0x01
#define F_SYN 0x02
#define F_RST 0x04
#define F_PSH 0x08
#define F_ACK 0x10

enum { S_CLOSED, S_SYN_SENT, S_EST, S_FIN_WAIT1, S_FIN_WAIT2, S_CLOSE_WAIT, S_CLOSING, S_LAST_ACK, S_TIME_WAIT };

struct tcp_conn {
    int st;
    uint8_t rip[4];
    uint16_t lport, rport;
    uint32_t iss, snd_una, snd_nxt, snd_wnd;
    uint32_t irs, rcv_nxt;
    uint16_t mss;
    int fin_queued, fin_sent, fin_rcvd, err, probe;
    uint32_t retries, rto;
    uint64_t rto_deadline, tw_deadline;
    int rto_armed;
    uint32_t rx_head, rx_tail;               /* byte counters; the index is the value modulo RXBUF */
    uint32_t tx_start, tx_len;               /* tx_start = ring index of the oldest unacknowledged byte */
    uint8_t rx[RXBUF];
    uint8_t tx[TXBUF];
};

static struct tcp_conn conns[TCP_MAX_CONN];

static inline int seq_lt(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static inline int seq_gt(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }
static inline uint32_t min32(uint32_t a, uint32_t b) { return a < b ? a : b; }

static uint16_t rx_window(const struct tcp_conn *c) { return (uint16_t)(RXBUF - (c->rx_head - c->rx_tail)); }

/* ---- Segment output ---- */

static int emit(const uint8_t *rip, uint16_t lport, uint16_t rport, uint32_t seq, uint32_t ack,
                uint8_t flags, uint16_t wnd, const uint8_t *data, uint16_t len, int mss_opt) {
    uint8_t seg[24 + MSS_MAX];
    unsigned hl = mss_opt ? 24 : 20;
    wr16(seg, lport);
    wr16(seg + 2, rport);
    wr32(seg + 4, seq);
    wr32(seg + 8, ack);
    seg[12] = (uint8_t)((hl / 4) << 4);
    seg[13] = flags;
    wr16(seg + 14, wnd);
    wr16(seg + 16, 0);
    wr16(seg + 18, 0);
    if (mss_opt) { seg[20] = 2; seg[21] = 4; wr16(seg + 22, MSS_MAX); }
    if (len) memcpy(seg + hl, data, len);
    uint32_t s = 0;
    s = net_csum_add(s, net_cfg.ip, 4);
    s = net_csum_add(s, rip, 4);
    s += 6;
    s += hl + len;
    s = net_csum_add(s, seg, hl + len);
    wr16(seg + 16, net_csum_fold(s));
    return ip_send_nb(rip, 6, seg, (uint16_t)(hl + len));
}

static void xmit(struct tcp_conn *c, uint32_t seq, uint8_t flags, const uint8_t *data, uint16_t len) {
    emit(c->rip, c->lport, c->rport, seq, c->rcv_nxt, flags, rx_window(c), data, len, 0);
}

static void arm(struct tcp_conn *c) {
    c->rto_armed = 1;
    c->rto_deadline = timer_get_ticks() + c->rto;
}

static void copy_from_tx(const struct tcp_conn *c, uint32_t offset, uint8_t *dst, uint32_t n) {
    uint32_t idx = (c->tx_start + offset) % TXBUF;
    uint32_t first = min32(n, TXBUF - idx);
    memcpy(dst, c->tx + idx, first);
    if (n > first) memcpy(dst + first, c->tx, n - first);
}

static void tcp_output(struct tcp_conn *c) {
    if (c->st != S_EST && c->st != S_CLOSE_WAIT) return;
    for (;;) {
        uint32_t flight = c->snd_nxt - c->snd_una;               /* no FIN outstanding in these states */
        uint32_t unsent = c->tx_len - flight;
        if (!unsent) break;
        uint32_t wnd = c->snd_wnd > SND_CAP ? SND_CAP : c->snd_wnd;
        if (c->probe && wnd <= flight) { wnd = flight + 1; c->probe = 0; }   /* zero-window probe: one byte */
        if (flight >= wnd) break;
        uint32_t n = min32(min32(unsent, c->mss), wnd - flight);
        uint8_t buf[MSS_MAX];
        copy_from_tx(c, flight, buf, n);
        xmit(c, c->snd_nxt, (uint8_t)(F_ACK | (n == unsent ? F_PSH : 0)), buf, (uint16_t)n);
        c->snd_nxt += n;
        if (!c->rto_armed) arm(c);
    }
    if (c->fin_queued && !c->fin_sent && c->tx_len == c->snd_nxt - c->snd_una) {
        xmit(c, c->snd_nxt, F_FIN | F_ACK, 0, 0);
        c->snd_nxt++;
        c->fin_sent = 1;
        c->st = (c->st == S_EST) ? S_FIN_WAIT1 : S_LAST_ACK;
        if (!c->rto_armed) arm(c);
    }
    if (!c->rto_armed && c->tx_len > c->snd_nxt - c->snd_una && c->snd_wnd == 0) arm(c);   /* wait, then probe */
}

/* ---- Timers: retransmission, zero-window probes, TIME_WAIT ---- */

static void abort_conn(struct tcp_conn *c, int err) { c->err = err; c->st = S_CLOSED; }

void tcp_timers(void) {
    uint64_t now = timer_get_ticks();
    for (int i = 0; i < TCP_MAX_CONN; i++) {
        struct tcp_conn *c = &conns[i];
        if (c->st == S_CLOSED) continue;
        if (c->st == S_TIME_WAIT) { if (now >= c->tw_deadline) c->st = S_CLOSED; continue; }
        if (!c->rto_armed || now < c->rto_deadline) continue;

        uint32_t flight = c->snd_nxt - c->snd_una;
        if (c->st == S_SYN_SENT) {
            if (++c->retries > MAX_RETRIES) { abort_conn(c, -3); continue; }
            emit(c->rip, c->lport, c->rport, c->iss, 0, F_SYN, rx_window(c), 0, 0, 1);
        } else if (flight == 0) {                                /* nothing in flight: zero-window probe */
            c->rto_armed = 0;
            if (c->snd_wnd == 0 && c->tx_len > 0) { c->probe = 1; tcp_output(c); }
            if (!c->rto_armed && c->tx_len > 0) arm(c);
            continue;
        } else {
            if (++c->retries > MAX_RETRIES) { abort_conn(c, -3); continue; }
            uint32_t data_out = flight - (c->fin_sent ? 1 : 0);
            if (data_out > 0) {
                uint8_t buf[MSS_MAX];
                uint32_t n = min32(data_out, c->mss);
                copy_from_tx(c, 0, buf, n);
                xmit(c, c->snd_una, F_ACK | F_PSH, buf, (uint16_t)n);       /* resend the first unacknowledged segment */
            } else {
                xmit(c, c->snd_una, F_FIN | F_ACK, 0, 0);                   /* only our FIN is missing */
            }
        }
        c->rto = min32(c->rto * 2, RTO_MAX);
        arm(c);
    }
}

/* ---- Segment input ---- */

static void conn_input(struct tcp_conn *c, uint32_t seq, uint32_t ack, uint8_t flags, uint16_t win,
                       const uint8_t *seg, unsigned hl, const uint8_t *data, unsigned dlen) {
    if (c->st == S_SYN_SENT) {
        if ((flags & F_ACK) && ack != c->iss + 1) {
            if (!(flags & F_RST)) emit(c->rip, c->lport, c->rport, ack, 0, F_RST, 0, 0, 0, 0);
            return;
        }
        if (flags & F_RST) { if (flags & F_ACK) abort_conn(c, -2); return; }       /* refused */
        if ((flags & F_SYN) && (flags & F_ACK)) {
            c->irs = seq;
            c->rcv_nxt = seq + 1;
            c->snd_una = ack;
            c->snd_wnd = win;
            c->mss = 536;                                                           /* default when the peer sends no option */
            for (unsigned i = 20; i + 1 < hl;) {
                uint8_t kind = seg[i];
                if (kind == 0) break;
                if (kind == 1) { i++; continue; }
                uint8_t l = seg[i + 1];
                if (l < 2 || i + l > hl) break;
                if (kind == 2 && l == 4) { uint16_t m = rd16(seg + i + 2); c->mss = m > MSS_MAX ? MSS_MAX : (m < 64 ? 64 : m); }
                i += l;
            }
            c->st = S_EST;
            c->rto_armed = 0;
            c->retries = 0;
            c->rto = RTO_INIT;
            xmit(c, c->snd_nxt, F_ACK, 0, 0);
        }
        return;
    }

    /* synchronized states */
    if (flags & F_RST) {
        int32_t d = (int32_t)(seq - c->rcv_nxt);
        if (d >= 0 && d <= 65535) abort_conn(c, -1);                                /* reset by peer */
        return;
    }
    if (flags & F_SYN) {                                                            /* duplicate SYN-ACK: just ACK again */
        if (seq == c->irs) xmit(c, c->snd_nxt, F_ACK, 0, 0);
        return;
    }
    if (!(flags & F_ACK)) return;

    if (seq_gt(ack, c->snd_nxt)) { xmit(c, c->snd_nxt, F_ACK, 0, 0); return; }     /* acknowledges something we never sent */
    if (!seq_lt(ack, c->snd_una)) c->snd_wnd = win;
    if (seq_gt(ack, c->snd_una)) {
        uint32_t acked = ack - c->snd_una;
        int fin_acked = c->fin_sent && ack == c->snd_nxt;
        uint32_t data_acked = acked - (fin_acked ? 1 : 0);
        if (data_acked > c->tx_len) data_acked = c->tx_len;
        c->tx_start = (c->tx_start + data_acked) % TXBUF;
        c->tx_len -= data_acked;
        c->snd_una = ack;
        c->retries = 0;
        c->rto = RTO_INIT;
        if (c->snd_una == c->snd_nxt) c->rto_armed = 0; else arm(c);
        if (fin_acked) {
            if (c->st == S_FIN_WAIT1) c->st = S_FIN_WAIT2;
            else if (c->st == S_CLOSING) { c->st = S_TIME_WAIT; c->tw_deadline = timer_get_ticks() + TIME_WAIT_TICKS; }
            else if (c->st == S_LAST_ACK) { c->st = S_CLOSED; return; }
        }
    }

    int need_ack = 0;
    if (c->st == S_EST || c->st == S_FIN_WAIT1 || c->st == S_FIN_WAIT2) {
        const uint8_t *p = data;
        uint32_t n = dlen, s = seq;
        int fin = (flags & F_FIN) != 0;
        if (seq_lt(s, c->rcv_nxt)) {                                                /* retransmitted data: skip what we already have */
            uint32_t overlap = c->rcv_nxt - s;
            if (overlap > n) { n = 0; fin = 0; need_ack = 1; }                      /* all old, including any FIN */
            else { p += overlap; n -= overlap; s = c->rcv_nxt; }
        }
        if (s == c->rcv_nxt) {
            uint32_t room = RXBUF - (c->rx_head - c->rx_tail);
            uint32_t take = min32(n, room);
            for (uint32_t i = 0; i < take; i++) c->rx[(c->rx_head + i) % RXBUF] = p[i];
            c->rx_head += take;
            c->rcv_nxt += take;
            if (take) need_ack = 1;
            if (take < n) need_ack = 1;                                             /* did not fit: peer must resend */
            else if (fin) {
                c->rcv_nxt++;
                c->fin_rcvd = 1;
                need_ack = 1;
                if (c->st == S_EST) c->st = S_CLOSE_WAIT;
                else if (c->st == S_FIN_WAIT1) c->st = S_CLOSING;
                else { c->st = S_TIME_WAIT; c->tw_deadline = timer_get_ticks() + TIME_WAIT_TICKS; }
            }
        } else if (seq_gt(s, c->rcv_nxt)) {
            need_ack = 1;                                                           /* a gap: duplicate ACK asks for the missing piece */
        }
    } else if (dlen > 0 || (flags & F_FIN)) {
        need_ack = 1;                                                               /* retransmission after we already saw the FIN */
        if (c->st == S_TIME_WAIT) c->tw_deadline = timer_get_ticks() + TIME_WAIT_TICKS;
    }
    if (need_ack && c->st != S_CLOSED) xmit(c, c->snd_nxt, F_ACK, 0, 0);
    tcp_output(c);
}

void tcp_input(const uint8_t *src_ip, const uint8_t *seg, uint16_t len) {
    if (len < 20) return;
    unsigned hl = (unsigned)(seg[12] >> 4) * 4;
    if (hl < 20 || hl > len) return;
    uint32_t s = 0;
    s = net_csum_add(s, src_ip, 4);
    s = net_csum_add(s, net_cfg.ip, 4);
    s += 6;
    s += len;
    s = net_csum_add(s, seg, len);
    if (net_csum_fold(s) != 0) return;

    uint16_t sp = rd16(seg), dp = rd16(seg + 2);
    uint32_t seq = rd32(seg + 4), ack = rd32(seg + 8);
    uint8_t flags = seg[13];
    uint16_t win = rd16(seg + 14);
    const uint8_t *data = seg + hl;
    unsigned dlen = len - hl;

    for (int i = 0; i < TCP_MAX_CONN; i++) {
        struct tcp_conn *c = &conns[i];
        if (c->st != S_CLOSED && c->lport == dp && c->rport == sp && memcmp(c->rip, src_ip, 4) == 0) {
            conn_input(c, seq, ack, flags, win, seg, hl, data, dlen);
            return;
        }
    }
    if (flags & F_RST) return;                                                      /* no connection: answer with a reset */
    if (flags & F_ACK) emit(src_ip, dp, sp, ack, 0, F_RST, 0, 0, 0, 0);
    else emit(src_ip, dp, sp, 0, seq + dlen + ((flags & F_SYN) ? 1 : 0) + ((flags & F_FIN) ? 1 : 0), F_RST | F_ACK, 0, 0, 0, 0);
}

/* ---- Application interface ---- */

static int cond_connected(void *a) { return ((struct tcp_conn *)a)->st != S_SYN_SENT; }
static int cond_txspace(void *a) {
    struct tcp_conn *c = a;
    return c->tx_len < TXBUF || c->err || (c->st != S_EST && c->st != S_CLOSE_WAIT);
}
static int cond_rx(void *a) {
    struct tcp_conn *c = a;
    return c->rx_head != c->rx_tail || c->fin_rcvd || c->err || c->st == S_CLOSED;
}
static int cond_closed(void *a) { struct tcp_conn *c = a; return c->st == S_CLOSED || c->st == S_TIME_WAIT; }

static struct tcp_conn *alloc_conn(void) {
    for (int i = 0; i < TCP_MAX_CONN; i++) if (conns[i].st == S_CLOSED) return &conns[i];
    for (int i = 0; i < TCP_MAX_CONN; i++) if (conns[i].st == S_TIME_WAIT) return &conns[i];
    return 0;
}

tcp_conn_t *tcp_connect(const uint8_t ip[4], uint16_t port, uint32_t timeout_ticks) {
    if (net_resolve_hop(ip) != 0) return 0;                                         /* ARP first: segments never wait */
    struct tcp_conn *c = alloc_conn();
    if (!c) return 0;
    memset(c, 0, sizeof(*c));
    memcpy(c->rip, ip, 4);
    for (;;) {                                                                      /* pick a local port nobody uses */
        c->lport = (uint16_t)(49152 + (net_rand64() & 0x3FFF));
        int used = 0;
        for (int i = 0; i < TCP_MAX_CONN; i++)
            if (&conns[i] != c && conns[i].st != S_CLOSED && conns[i].lport == c->lport) used = 1;
        if (!used) break;
    }
    c->rport = port;
    c->iss = (uint32_t)net_rand64();
    c->snd_una = c->iss;
    c->snd_nxt = c->iss + 1;
    c->mss = 536;
    c->rto = RTO_INIT;
    c->st = S_SYN_SENT;
    emit(c->rip, c->lport, c->rport, c->iss, 0, F_SYN, rx_window(c), 0, 0, 1);
    arm(c);

    net_wait(cond_connected, c, timeout_ticks);
    if (c->st != S_EST) { c->st = S_CLOSED; return 0; }
    return c;
}

int tcp_send(tcp_conn_t *c, const void *data, size_t len) {
    const uint8_t *p = data;
    size_t left = len;
    while (left) {
        if (c->err || c->fin_queued || (c->st != S_EST && c->st != S_CLOSE_WAIT)) return -1;
        uint32_t space = TXBUF - c->tx_len;
        if (space == 0) {
            tcp_output(c);
            if (net_wait(cond_txspace, c, 1500) <= 0) return -1;
            continue;
        }
        uint32_t n = left < space ? (uint32_t)left : space;
        uint32_t idx = (c->tx_start + c->tx_len) % TXBUF;
        uint32_t first = min32(n, TXBUF - idx);
        memcpy(c->tx + idx, p, first);
        if (n > first) memcpy(c->tx, p + first, n - first);
        c->tx_len += n;
        p += n;
        left -= n;
        tcp_output(c);
    }
    return (int)len;
}

int tcp_recv(tcp_conn_t *c, void *buf, size_t max, uint32_t timeout_ticks) {
    int r = net_wait(cond_rx, c, timeout_ticks);
    uint32_t avail = c->rx_head - c->rx_tail;
    if (avail == 0) {
        if (c->err) return -1;
        if (c->fin_rcvd || c->st == S_CLOSED) return 0;
        return r < 0 ? -3 : -2;
    }
    uint32_t n = avail < max ? avail : (uint32_t)max;
    uint8_t *out = buf;
    uint16_t before = rx_window(c);
    for (uint32_t i = 0; i < n; i++) out[i] = c->rx[(c->rx_tail + i) % RXBUF];
    c->rx_tail += n;
    if (before < c->mss && rx_window(c) >= c->mss && c->st != S_CLOSED)            /* the window was closed or tiny: tell the peer */
        xmit(c, c->snd_nxt, F_ACK, 0, 0);
    return (int)n;
}

void tcp_close(tcp_conn_t *c) {
    if (c->st == S_CLOSED) return;
    if (c->st == S_EST || c->st == S_CLOSE_WAIT) {
        c->fin_queued = 1;
        tcp_output(c);
        net_wait(cond_closed, c, 300);
    }
    if (c->st != S_CLOSED && c->st != S_TIME_WAIT)
        emit(c->rip, c->lport, c->rport, c->snd_nxt, c->rcv_nxt, F_RST | F_ACK, 0, 0, 0, 0);   /* peer never finished: reset */
    c->st = S_CLOSED;
}
