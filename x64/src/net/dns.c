#include "dns.h"
#include "net.h"
#include "netp.h"
#include "udp.h"
#include "string.h"
#include "timer.h"

static struct { uint16_t id; int done; int rcode; int found; uint8_t ip[4]; } q;

static int cond_done(void *a) { (void)a; return q.done; }

/* Skip an encoded name starting at p; returns the position after it, or NULL if malformed */
static const uint8_t *skip_name(const uint8_t *p, const uint8_t *end) {
    for (;;) {
        if (p >= end) return 0;
        uint8_t c = *p;
        if (c == 0) return p + 1;
        if ((c & 0xC0) == 0xC0) return (p + 2 <= end) ? p + 2 : 0;     /* compression pointer ends the name */
        if (c > 63) return 0;
        p += 1 + c;
    }
}

static void on_dns(const uint8_t *src_ip, uint16_t sport, const uint8_t *p, uint16_t len, void *ctx) {
    (void)src_ip; (void)ctx;
    if (sport != 53 || len < 12 || q.done) return;
    if (rd16(p) != q.id || !(p[2] & 0x80)) return;               /* not the answer to our query */
    q.rcode = p[3] & 0x0F;
    unsigned qd = rd16(p + 4), an = rd16(p + 6);
    const uint8_t *end = p + len, *r = p + 12;
    for (unsigned i = 0; i < qd; i++) {
        r = skip_name(r, end);
        if (!r || r + 4 > end) { q.done = 1; return; }
        r += 4;
    }
    for (unsigned i = 0; i < an; i++) {
        r = skip_name(r, end);
        if (!r || r + 10 > end) break;
        uint16_t type = rd16(r), cls = rd16(r + 2), rdl = rd16(r + 8);
        r += 10;
        if (r + rdl > end) break;
        if (type == 1 && cls == 1 && rdl == 4) { memcpy(q.ip, r, 4); q.found = 1; break; }   /* skips CNAMEs */
        r += rdl;
    }
    q.done = 1;
}

/* Encode "a.b.c" as 1a1b1c0; returns the encoded length or -1 */
static int encode_name(const char *name, uint8_t *out) {
    int pos = 0;
    while (*name) {
        const char *dot = name;
        while (*dot && *dot != '.') dot++;
        size_t l = (size_t)(dot - name);
        if (l == 0 || l > 63 || pos + 1 + (int)l > 253) return -1;
        out[pos++] = (uint8_t)l;
        memcpy(out + pos, name, l);
        pos += (int)l;
        name = *dot ? dot + 1 : dot;
        if (*dot && !*name) return -1;                           /* trailing dot-dot */
    }
    out[pos++] = 0;
    return pos;
}

int dns_resolve(const char *name, uint8_t out[4]) {
    static uint16_t counter;
    uint8_t query[12 + 256 + 4];
    memset(query, 0, 12);
    int nl = encode_name(name, query + 12);
    if (nl < 0 || *name == 0) return -3;
    wr16(query + 12 + nl, 1);                                    /* type A */
    wr16(query + 12 + nl + 2, 1);                                /* class IN */
    uint16_t qlen = (uint16_t)(12 + nl + 4);
    query[2] = 0x01;                                             /* recursion desired */
    wr16(query + 4, 1);

    uint8_t zero[4] = {0, 0, 0, 0};
    if (memcmp(net_cfg.dns, zero, 4) == 0) return -1;

    uint16_t sport = udp_ephemeral_port();
    if (udp_bind(sport, on_dns, 0) != 0) return -1;
    int result = -1;
    for (int attempt = 0; attempt < 3; attempt++) {
        memset(&q, 0, sizeof(q));
        q.id = (uint16_t)(net_rand64() ^ ++counter);
        wr16(query, q.id);
        if (udp_send(net_cfg.dns, sport, 53, query, qlen) != 0) continue;
        int r = net_wait(cond_done, 0, 200);
        if (r < 0) { result = -4; break; }
        if (q.done) {
            if (q.found) { memcpy(out, q.ip, 4); result = 0; }
            else result = -2;                                    /* NXDOMAIN or no A record */
            break;
        }
    }
    udp_unbind(sport);
    return result;
}

int net_resolve(const char *name, uint8_t out[4]) {
    if (net_parse_ip(name, out) == 0) return 0;
    return dns_resolve(name, out);
}
