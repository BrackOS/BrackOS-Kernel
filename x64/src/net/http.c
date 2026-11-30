#include "http.h"
#include "dns.h"
#include "tcp.h"
#include "tls.h"
#include "string.h"

#define HDR_MAX   2048
#define MAX_REDIRECTS 5

typedef struct { char host[64]; uint16_t port; char path[300]; int tls; } url_t;

static int to_lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static int starts_ci(const char *s, const char *prefix) {
    while (*prefix) { if (to_lower((unsigned char)*s) != to_lower((unsigned char)*prefix)) return 0; s++; prefix++; }
    return 1;
}

static int parse_url(const char *u, url_t *out) {
    out->tls = 0;
    if (starts_ci(u, "https://")) { out->tls = 1; u += 8; }
    else if (starts_ci(u, "http://")) u += 7;
    else return HTTP_E_URL;
    size_t n = 0;
    while (*u && *u != ':' && *u != '/') { if (n >= sizeof(out->host) - 1) return HTTP_E_URL; out->host[n++] = *u++; }
    out->host[n] = 0;
    if (n == 0) return HTTP_E_URL;
    out->port = out->tls ? 443 : 80;
    if (*u == ':') {
        u++;
        unsigned port = 0;
        if (*u < '0' || *u > '9') return HTTP_E_URL;
        while (*u >= '0' && *u <= '9') { port = port * 10 + (unsigned)(*u - '0'); if (port > 65535) return HTTP_E_URL; u++; }
        if (port == 0) return HTTP_E_URL;
        out->port = (uint16_t)port;
    }
    if (*u == 0) { strcpy(out->path, "/"); return 0; }
    if (*u != '/') return HTTP_E_URL;
    if (strlen(u) >= sizeof(out->path)) return HTTP_E_URL;
    strcpy(out->path, u);
    return 0;
}

static size_t append(char *buf, size_t cap, size_t pos, const char *s) {
    while (*s && pos + 1 < cap) buf[pos++] = *s++;
    buf[pos] = 0;
    return pos;
}

/* Value of header `name` (lower case, with the colon) in a NUL-terminated header block, or NULL */
static const char *find_header(const char *hdr, const char *name) {
    const char *line = strchr(hdr, '\n');
    while (line) {
        line++;
        if (starts_ci(line, name)) {
            const char *v = line + strlen(name);
            while (*v == ' ' || *v == '\t') v++;
            return v;
        }
        line = strchr(line, '\n');
    }
    return 0;
}

static size_t line_len(const char *v) { size_t n = 0; while (v[n] && v[n] != '\r' && v[n] != '\n') n++; return n; }

/* ---- Body decoding ---- */

enum { CH_SIZE, CH_EXT, CH_DATA, CH_AFTER, CH_DONE };

typedef struct {
    int chunked, have_length, done;
    uint64_t remaining;
    int state;
    uint32_t acc;
} body_t;

static int deliver(http_sink_t sink, void *ctx, http_info_t *info, const uint8_t *d, size_t n) {
    if (n == 0) return 0;
    info->body_bytes += (uint32_t)n;
    return sink(ctx, d, n) ? HTTP_E_ABORT : 0;
}

static int body_feed(body_t *b, const uint8_t *d, size_t n, http_sink_t sink, void *ctx, http_info_t *info) {
    if (!b->chunked) {
        size_t take = n;
        if (b->have_length && take > b->remaining) take = (size_t)b->remaining;
        int r = deliver(sink, ctx, info, d, take);
        if (r) return r;
        if (b->have_length) { b->remaining -= take; if (b->remaining == 0) b->done = 1; }
        return 0;
    }
    size_t i = 0;
    while (i < n && !b->done) {
        switch (b->state) {
            case CH_SIZE: {
                uint8_t c = d[i++];
                int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
                if (v >= 0) { if (b->acc > 0x0FFFFFFF) return HTTP_E_PROTO; b->acc = b->acc * 16 + (uint32_t)v; }
                else if (c == ';') b->state = CH_EXT;
                else if (c == '\n') {
                    if (b->acc == 0) { b->done = 1; b->state = CH_DONE; }
                    else { b->remaining = b->acc; b->state = CH_DATA; }
                } else if (c != '\r' && c != ' ') return HTTP_E_PROTO;
                break;
            }
            case CH_EXT:
                if (d[i++] == '\n') {
                    if (b->acc == 0) { b->done = 1; b->state = CH_DONE; }
                    else { b->remaining = b->acc; b->state = CH_DATA; }
                }
                break;
            case CH_DATA: {
                size_t take = n - i;
                if (take > b->remaining) take = (size_t)b->remaining;
                int r = deliver(sink, ctx, info, d + i, take);
                if (r) return r;
                i += take;
                b->remaining -= take;
                if (b->remaining == 0) b->state = CH_AFTER;
                break;
            }
            case CH_AFTER:                                   /* the CRLF after a chunk */
                if (d[i++] == '\n') { b->state = CH_SIZE; b->acc = 0; }
                break;
            default:
                return 0;
        }
    }
    return 0;
}

/* ---- Connection: plain TCP or TCP with TLS on top ---- */

static int tcp_io_send(void *ctx, const uint8_t *d, size_t n) { return tcp_send((tcp_conn_t *)ctx, d, n) < 0 ? -1 : 0; }
static int tcp_io_recv(void *ctx, uint8_t *buf, size_t max, uint32_t ticks) { return tcp_recv((tcp_conn_t *)ctx, buf, max, ticks); }

typedef struct { tcp_conn_t *tcp; tls_t *tls; } conn_t;

static int conn_send(conn_t *c, const void *d, size_t n) { return c->tls ? tls_send(c->tls, d, n) : tcp_send(c->tcp, d, n); }
static int conn_recv(conn_t *c, void *buf, size_t max, uint32_t ticks) { return c->tls ? tls_recv(c->tls, buf, max, ticks) : tcp_recv(c->tcp, buf, max, ticks); }
static void conn_close(conn_t *c) { if (c->tls) tls_close(c->tls); tcp_close(c->tcp); }

static void append_port(char *buf, size_t cap, size_t *pos, uint16_t port) {
    char num[8], tmp[6];
    int k = 0, v = port;
    while (v) { tmp[k++] = (char)('0' + v % 10); v /= 10; }
    num[0] = ':';
    for (int i = 0; i < k; i++) num[1 + i] = tmp[k - 1 - i];
    num[1 + k] = 0;
    *pos = append(buf, cap, *pos, num);
}

/* ---- One request ---- */

static int http_once(const url_t *u, http_sink_t sink, void *ctx, http_info_t *info, int *redirect) {
    *redirect = 0;
    uint8_t ip[4];
    if (net_resolve(u->host, ip) != 0) return HTTP_E_DNS;
    tcp_conn_t *tcp = tcp_connect(ip, u->port, 1000);
    if (!tcp) return HTTP_E_CONNECT;
    conn_t conn = { tcp, 0 };
    conn_t *c = &conn;
    if (u->tls) {
        tls_io_t io = { tcp_io_send, tcp_io_recv, tcp };
        conn.tls = tls_connect(&io, u->host);
        if (!conn.tls) { tcp_close(tcp); return HTTP_E_TLS; }
    }

    static char req[512];
    size_t p = 0;
    p = append(req, sizeof(req), p, "GET ");
    p = append(req, sizeof(req), p, u->path);
    p = append(req, sizeof(req), p, " HTTP/1.1\r\nHost: ");
    p = append(req, sizeof(req), p, u->host);
    if (u->port != (u->tls ? 443 : 80)) append_port(req, sizeof(req), &p, u->port);
    p = append(req, sizeof(req), p, "\r\nUser-Agent: BrackOS\r\nAccept: */*\r\nConnection: close\r\n\r\n");
    if (conn_send(c, req, p) < 0) { conn_close(c); return HTTP_E_IO; }

    static char hdr[HDR_MAX];
    size_t hlen = 0;
    int headers_done = 0, result = 0, eof = 0;
    body_t body;
    memset(&body, 0, sizeof(body));
    static uint8_t buf[1460];

    for (;;) {
        int n = conn_recv(c, buf, sizeof(buf), 1500);        /* 15 s without data = give up */
        if (n == 0) { eof = 1; break; }
        if (n < 0) { result = HTTP_E_IO; break; }

        size_t off = 0;
        if (!headers_done) {
            size_t take = (size_t)n;
            if (hlen + take > HDR_MAX - 1) take = HDR_MAX - 1 - hlen;
            memcpy(hdr + hlen, buf, take);
            size_t from = hlen >= 3 ? hlen - 3 : 0;
            hlen += take;
            hdr[hlen] = 0;
            char *end = 0;
            for (size_t i = from; i + 3 < hlen; i++)
                if (hdr[i] == '\r' && hdr[i + 1] == '\n' && hdr[i + 2] == '\r' && hdr[i + 3] == '\n') { end = hdr + i; break; }
            if (!end) {
                if (hlen >= HDR_MAX - 1) { result = HTTP_E_PROTO; break; }
                continue;
            }
            size_t hdr_bytes = (size_t)(end - hdr) + 4;       /* header length including the blank line */
            off = (size_t)n - (hlen - hdr_bytes);             /* where the body starts inside this chunk */
            end[2] = 0;                                       /* terminate the header block */
            hlen = hdr_bytes;
            headers_done = 1;

            if (strlen(hdr) < 12 || !starts_ci(hdr, "HTTP/1.")) { result = HTTP_E_PROTO; break; }
            int status = 0;
            const char *sp = hdr + 8;
            while (*sp == ' ') sp++;
            for (int i = 0; i < 3; i++) { if (sp[i] < '0' || sp[i] > '9') { status = -1; break; } status = status * 10 + (sp[i] - '0'); }
            if (status < 100) { result = HTTP_E_PROTO; break; }
            info->status = status;
            info->content_length = -1;

            const char *loc = find_header(hdr, "location:");
            if (loc) {
                size_t l = line_len(loc);
                if (l >= sizeof(info->location)) l = sizeof(info->location) - 1;
                memcpy(info->location, loc, l);
                info->location[l] = 0;
            }
            if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && loc) {
                *redirect = 1;                                /* the body of a redirect is not wanted */
                break;
            }
            const char *te = find_header(hdr, "transfer-encoding:");
            const char *cl = find_header(hdr, "content-length:");
            if (te && starts_ci(te, "chunked")) body.chunked = 1;
            else if (cl) {
                uint64_t v = 0;
                while (*cl >= '0' && *cl <= '9') { v = v * 10 + (uint64_t)(*cl - '0'); if (v > 0xFFFFFFFFull) break; cl++; }
                body.have_length = 1;
                body.remaining = v;
                info->content_length = (int64_t)v;
            }
            if (status < 200 || status == 204 || status == 304) { body.have_length = 1; body.remaining = 0; body.chunked = 0; }
            if (body.have_length && body.remaining == 0) body.done = 1;
        }
        if (!body.done && (size_t)n > off) {
            int r = body_feed(&body, buf + off, (size_t)n - off, sink, ctx, info);
            if (r) { result = r; break; }
        }
        if (body.done) break;
    }

    if (result == 0 && !*redirect && headers_done && !body.done) {
        if (!eof || body.chunked || body.have_length) result = HTTP_E_IO;     /* connection ended before the body did */
    }
    if (result == 0 && !headers_done) result = HTTP_E_IO;
    conn_close(c);
    return result;
}

int http_get(const char *url, http_sink_t sink, void *ctx, http_info_t *info) {
    char cur[400];
    memset(info, 0, sizeof(*info));
    info->content_length = -1;
    if (strlen(url) >= sizeof(cur)) return HTTP_E_URL;
    strcpy(cur, url);

    for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
        url_t u;
        int r = parse_url(cur, &u);
        if (r) return r;
        int redirect;
        info->body_bytes = 0;
        r = http_once(&u, sink, ctx, info, &redirect);
        if (r) return r;
        if (!redirect) return 0;

        if (hop == MAX_REDIRECTS) return HTTP_E_REDIRECTS;
        info->redirects++;
        const char *loc = info->location;
        if (loc[0] == '/') {                                  /* same host, new path */
            size_t p = append(cur, sizeof(cur), 0, u.tls ? "https://" : "http://");
            p = append(cur, sizeof(cur), p, u.host);
            if (u.port != (u.tls ? 443 : 80)) append_port(cur, sizeof(cur), &p, u.port);
            append(cur, sizeof(cur), p, loc);
        } else {
            if (strlen(loc) >= sizeof(cur)) return HTTP_E_URL;
            strcpy(cur, loc);
        }
    }
    return HTTP_E_REDIRECTS;
}
