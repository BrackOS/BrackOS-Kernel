#include "tls.h"
#include "crypto.h"
#include "string.h"

#define REC_MAX      16384
#define REC_BUF      (5 + REC_MAX + 256)
#define HS_MAX       24000
#define HS_TIMEOUT   1000                 /* ticks (10 ms each) to wait for each piece of the handshake */

#define CT_ALERT     21
#define CT_HANDSHAKE 22
#define CT_APPDATA   23

struct tls {
    tls_io_t io;
    uint8_t ckey[16], civ[12], skey[16], siv[12];
    uint64_t cseq, sseq;
    int tx_enc, rx_enc;
    sha256_t transcript;
    uint8_t rec[REC_BUF];                 /* one record as it came off the wire, or one being built */
    uint8_t plain[REC_MAX + 256];         /* decrypted record body */
    size_t plain_len, plain_off;
    int plain_type;
    uint8_t hs[HS_MAX];                   /* handshake bytes not yet consumed */
    size_t hs_len;
    int closed;
};

static const char *last_error = "";
const char *tls_error(void) { return last_error; }
static int fail(const char *why) { last_error = why; return -1; }

/* ---------------- key schedule ---------------- */

static void expand_label(uint8_t *out, size_t olen, const uint8_t secret[32], const char *label,
                         const uint8_t *ctx, size_t clen) {
    uint8_t info[2 + 1 + 6 + 12 + 1 + 32];
    size_t n = 0, ll = strlen(label);
    info[n++] = (uint8_t)(olen >> 8); info[n++] = (uint8_t)olen;
    info[n++] = (uint8_t)(6 + ll);
    memcpy(info + n, "tls13 ", 6); n += 6;
    memcpy(info + n, label, ll); n += ll;
    info[n++] = (uint8_t)clen;
    if (clen) memcpy(info + n, ctx, clen);
    n += clen;
    hkdf_expand(secret, info, n, out, olen);
}

static void derive_secret(uint8_t out[32], const uint8_t secret[32], const char *label, const uint8_t hash[32]) {
    expand_label(out, 32, secret, label, hash, 32);
}

static void traffic_keys(const uint8_t secret[32], uint8_t key[16], uint8_t iv[12]) {
    expand_label(key, 16, secret, "key", 0, 0);
    expand_label(iv, 12, secret, "iv", 0, 0);
}

static void snapshot(const sha256_t *c, uint8_t out[32]) { sha256_t copy = *c; sha256_final(&copy, out); }

/* ---------------- record layer ---------------- */

static void make_nonce(uint8_t nonce[12], const uint8_t iv[12], uint64_t seq) {
    memcpy(nonce, iv, 12);
    for (int i = 0; i < 8; i++) nonce[11 - i] ^= (uint8_t)(seq >> (8 * i));
}

static int send_record(tls_t *t, int type, const uint8_t *data, size_t len) {
    uint8_t *r = t->rec;
    if (!t->tx_enc) {
        r[0] = (uint8_t)type; r[1] = 3; r[2] = (type == CT_HANDSHAKE && t->cseq == 0 && !t->rx_enc) ? 1 : 3;
        r[3] = (uint8_t)(len >> 8); r[4] = (uint8_t)len;
        memcpy(r + 5, data, len);
        return t->io.send(t->io.ctx, r, 5 + len) == 0 ? 0 : fail("send failed");
    }
    size_t inner = len + 1;
    size_t total = inner + 16;
    r[0] = CT_APPDATA; r[1] = 3; r[2] = 3; r[3] = (uint8_t)(total >> 8); r[4] = (uint8_t)total;
    memcpy(r + 5, data, len);
    r[5 + len] = (uint8_t)type;
    uint8_t nonce[12];
    make_nonce(nonce, t->civ, t->cseq++);
    aes128_gcm_encrypt(t->ckey, nonce, r, 5, r + 5, inner, r + 5, r + 5 + inner);
    return t->io.send(t->io.ctx, r, 5 + total) == 0 ? 0 : fail("send failed");
}

static int read_exact(tls_t *t, uint8_t *buf, size_t n, uint32_t timeout) {
    while (n) {
        int r = t->io.recv(t->io.ctx, buf, n, timeout);
        if (r == 0) return fail("connection closed by the server");
        if (r < 0) return r == -2 ? -2 : fail("receive failed");
        buf += r; n -= (size_t)r;
    }
    return 0;
}

static const char *alert_text(int d) {
    switch (d) {
        case 0: return "close_notify";
        case 10: return "unexpected_message";
        case 40: return "handshake_failure";
        case 42: return "bad_certificate";
        case 47: return "illegal_parameter";
        case 70: return "protocol_version";
        case 80: return "internal_error";
        case 109: return "missing_extension";
        case 112: return "unrecognized_name";
        default: return "alert from server";
    }
}

/* Reads one record into t->plain; sets t->plain_type (the real content type). Returns 0, -1, or -2 on timeout. */
static int recv_record(tls_t *t, uint32_t timeout) {
    for (;;) {
        int r = read_exact(t, t->rec, 5, timeout);
        if (r) return r;
        size_t len = ((size_t)t->rec[3] << 8) | t->rec[4];
        if (len > REC_MAX + 256) return fail("record too large");
        r = read_exact(t, t->rec + 5, len, timeout);
        if (r) return r;
        int type = t->rec[0];
        if (!t->rx_enc) {
            if (type == 20) continue;                                    /* ChangeCipherSpec for middleboxes */
            if (len > REC_MAX) return fail("record too large");
            memcpy(t->plain, t->rec + 5, len);
            t->plain_len = len; t->plain_off = 0; t->plain_type = type;
            return 0;
        }
        if (type == 20) continue;
        if (type != CT_APPDATA) return fail("unexpected plaintext record");
        if (len < 17) return fail("record too short");
        uint8_t nonce[12];
        make_nonce(nonce, t->siv, t->sseq++);
        size_t clen = len - 16;
        if (aes128_gcm_decrypt(t->skey, nonce, t->rec, 5, t->rec + 5, clen, t->rec + 5 + clen, t->plain) != 0)
            return fail("record failed authentication");
        while (clen && t->plain[clen - 1] == 0) clen--;                  /* strip padding */
        if (!clen) return fail("empty record");
        t->plain_type = t->plain[clen - 1];
        t->plain_len = clen - 1; t->plain_off = 0;
        return 0;
    }
}

/* ---------------- handshake ---------------- */

/* Makes sure a whole handshake message is in t->hs; returns its total length (header included). */
static int next_hs_msg(tls_t *t) {
    for (;;) {
        if (t->hs_len >= 4) {
            size_t body = ((size_t)t->hs[1] << 16) | ((size_t)t->hs[2] << 8) | t->hs[3];
            if (body + 4 > HS_MAX) return fail("handshake message too large");
            if (t->hs_len >= body + 4) return (int)(body + 4);
        }
        int r = recv_record(t, HS_TIMEOUT);
        if (r) return r == -2 ? fail("timed out during the handshake") : r;
        if (t->plain_type == CT_ALERT) {
            last_error = t->plain_len >= 2 ? alert_text(t->plain[1]) : "alert from server";
            return -1;
        }
        if (t->plain_type != CT_HANDSHAKE) return fail("unexpected record during handshake");
        if (t->hs_len + t->plain_len > HS_MAX) return fail("handshake too large");
        memcpy(t->hs + t->hs_len, t->plain, t->plain_len);
        t->hs_len += t->plain_len;
    }
}

static void consume_hs(tls_t *t, size_t n) {
    memmove(t->hs, t->hs + n, t->hs_len - n);
    t->hs_len -= n;
}

static size_t put_u16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; return 2; }

static size_t build_client_hello(uint8_t *m, const char *host, const uint8_t random[32], const uint8_t sid[32], const uint8_t pub[32]) {
    size_t n = 4;                                        /* handshake header filled in at the end */
    m[n++] = 3; m[n++] = 3;                              /* legacy_version */
    memcpy(m + n, random, 32); n += 32;
    m[n++] = 32; memcpy(m + n, sid, 32); n += 32;
    n += put_u16(m + n, 2); m[n++] = 0x13; m[n++] = 0x01;   /* TLS_AES_128_GCM_SHA256 */
    m[n++] = 1; m[n++] = 0;                              /* no compression */
    size_t ext_len_at = n; n += 2;
    size_t ext_start = n;

    size_t hl = strlen(host);
    n += put_u16(m + n, 0x0000);                         /* server_name */
    n += put_u16(m + n, (unsigned)(hl + 5));
    n += put_u16(m + n, (unsigned)(hl + 3));
    m[n++] = 0;
    n += put_u16(m + n, (unsigned)hl);
    memcpy(m + n, host, hl); n += hl;

    n += put_u16(m + n, 0x000a); n += put_u16(m + n, 4); n += put_u16(m + n, 2); n += put_u16(m + n, 0x001d);   /* x25519 */

    static const uint16_t sigs[] = { 0x0403, 0x0503, 0x0603, 0x0804, 0x0805, 0x0806, 0x0807, 0x0401, 0x0501, 0x0601 };
    n += put_u16(m + n, 0x000d);
    n += put_u16(m + n, 2 + sizeof(sigs));
    n += put_u16(m + n, sizeof(sigs));
    for (unsigned i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++) n += put_u16(m + n, sigs[i]);

    n += put_u16(m + n, 0x002b); n += put_u16(m + n, 3); m[n++] = 2; m[n++] = 3; m[n++] = 4;     /* TLS 1.3 */
    n += put_u16(m + n, 0x002d); n += put_u16(m + n, 2); m[n++] = 1; m[n++] = 1;                 /* psk_dhe_ke */
    n += put_u16(m + n, 0x0033); n += put_u16(m + n, 38); n += put_u16(m + n, 36);               /* key_share */
    n += put_u16(m + n, 0x001d); n += put_u16(m + n, 32); memcpy(m + n, pub, 32); n += 32;

    put_u16(m + ext_len_at, (unsigned)(n - ext_start));
    m[0] = 1;                                            /* client_hello */
    size_t body = n - 4;
    m[1] = (uint8_t)(body >> 16); m[2] = (uint8_t)(body >> 8); m[3] = (uint8_t)body;
    return n;
}

tls_t *tls_connect(const tls_io_t *io, const char *host) {
    tls_t *t = tls_alloc(sizeof(tls_t));
    if (!t) { fail("out of memory"); return 0; }
    memset(t, 0, sizeof(*t));
    t->io = *io;
    last_error = "";
    if (strlen(host) > 253) { fail("host name too long"); tls_free(t); return 0; }

    uint8_t priv[32], pub[32], random[32], sid[32];
    tls_random(priv, 32); tls_random(random, 32); tls_random(sid, 32);
    x25519_base(pub, priv);

    uint8_t ch[700];
    size_t chlen = build_client_hello(ch, host, random, sid, pub);
    sha256_init(&t->transcript);
    sha256_update(&t->transcript, ch, chlen);
    if (send_record(t, CT_HANDSHAKE, ch, chlen)) goto bad;

    /* ServerHello */
    int len = next_hs_msg(t);
    if (len < 0) goto bad;
    {
        uint8_t *m = t->hs;
        static const uint8_t hrr[32] = { 0xCF,0x21,0xAD,0x74,0xE5,0x9A,0x61,0x11,0xBE,0x1D,0x8C,0x02,0x1E,0x65,0xB8,0x91,
                                         0xC2,0xA2,0x11,0x16,0x7A,0xBB,0x8C,0x5E,0x07,0x9E,0x09,0xE2,0xC8,0xA8,0x33,0x9C };
        if (m[0] != 2) { fail("expected ServerHello"); goto bad; }
        if (len < 4 + 2 + 32 + 1) { fail("short ServerHello"); goto bad; }
        if (!memcmp(m + 6, hrr, 32)) { fail("server asked for a retry (HelloRetryRequest), not supported"); goto bad; }
        size_t p = 4 + 2 + 32;
        size_t sidlen = m[p++];
        if (sidlen != 32 || p + sidlen + 5 > (size_t)len || memcmp(m + p, sid, 32)) { fail("bad session id in ServerHello"); goto bad; }
        p += sidlen;
        if (m[p] != 0x13 || m[p + 1] != 0x01) { fail("server chose a cipher suite we did not offer"); goto bad; }
        p += 2;
        if (m[p++] != 0) { fail("compression is not allowed"); goto bad; }
        size_t ext_total = ((size_t)m[p] << 8) | m[p + 1]; p += 2;
        if (p + ext_total > (size_t)len) { fail("bad ServerHello extensions"); goto bad; }
        size_t end = p + ext_total;
        int version_ok = 0, have_key = 0;
        uint8_t server_pub[32];
        while (p + 4 <= end) {
            unsigned et = ((unsigned)m[p] << 8) | m[p + 1], el = ((unsigned)m[p + 2] << 8) | m[p + 3];
            p += 4;
            if (p + el > end) { fail("bad ServerHello extension"); goto bad; }
            if (et == 0x002b && el == 2 && m[p] == 3 && m[p + 1] == 4) version_ok = 1;
            if (et == 0x0033 && el == 36 && m[p] == 0x00 && m[p + 1] == 0x1d && m[p + 2] == 0 && m[p + 3] == 32) { memcpy(server_pub, m + p + 4, 32); have_key = 1; }
            p += el;
        }
        if (!version_ok) { fail("server did not agree to TLS 1.3"); goto bad; }
        if (!have_key) { fail("server sent no x25519 key"); goto bad; }

        sha256_update(&t->transcript, m, (size_t)len);
        consume_hs(t, (size_t)len);

        uint8_t shared[32], zero[32] = {0}, diff = 0;
        x25519(shared, priv, server_pub);
        for (int i = 0; i < 32; i++) diff |= shared[i];
        if (!diff) { fail("bad key share from server"); goto bad; }

        uint8_t early[32], derived[32], hs_secret[32], th[32], empty_hash[32];
        sha256("", 0, empty_hash);
        hkdf_extract(0, 0, zero, 32, early);
        derive_secret(derived, early, "derived", empty_hash);
        hkdf_extract(derived, 32, shared, 32, hs_secret);
        snapshot(&t->transcript, th);
        uint8_t c_hs[32], s_hs[32];
        derive_secret(c_hs, hs_secret, "c hs traffic", th);
        derive_secret(s_hs, hs_secret, "s hs traffic", th);
        traffic_keys(s_hs, t->skey, t->siv); t->sseq = 0; t->rx_enc = 1;

        /* encrypted server messages up to and including Finished */
        uint8_t s_fin_key[32];
        expand_label(s_fin_key, 32, s_hs, "finished", 0, 0);
        for (;;) {
            len = next_hs_msg(t);
            if (len < 0) goto bad;
            int type = t->hs[0];
            if (type == 13) { fail("server wants a client certificate, not supported"); goto bad; }
            if (type == 20) {
                uint8_t th2[32], expect[32];
                snapshot(&t->transcript, th2);
                hmac_sha256(s_fin_key, 32, th2, 32, expect);
                if (len != 4 + 32 || memcmp(expect, t->hs + 4, 32)) { fail("server Finished did not verify"); goto bad; }
                sha256_update(&t->transcript, t->hs, (size_t)len);
                consume_hs(t, (size_t)len);
                break;
            }
            sha256_update(&t->transcript, t->hs, (size_t)len);        /* EncryptedExtensions, Certificate, CertificateVerify: not inspected */
            consume_hs(t, (size_t)len);
        }

        /* application keys and our Finished */
        uint8_t th3[32], derived2[32], master[32], c_ap[32], s_ap[32];
        snapshot(&t->transcript, th3);
        derive_secret(derived2, hs_secret, "derived", empty_hash);
        hkdf_extract(derived2, 32, zero, 32, master);
        derive_secret(c_ap, master, "c ap traffic", th3);
        derive_secret(s_ap, master, "s ap traffic", th3);

        static const uint8_t ccs[6] = { 20, 3, 3, 0, 1, 1 };
        if (t->io.send(t->io.ctx, ccs, 6) != 0) { fail("send failed"); goto bad; }
        traffic_keys(c_hs, t->ckey, t->civ); t->cseq = 0; t->tx_enc = 1;
        uint8_t c_fin_key[32], verify[32], fin[4 + 32];
        expand_label(c_fin_key, 32, c_hs, "finished", 0, 0);
        hmac_sha256(c_fin_key, 32, th3, 32, verify);
        fin[0] = 20; fin[1] = 0; fin[2] = 0; fin[3] = 32;
        memcpy(fin + 4, verify, 32);
        if (send_record(t, CT_HANDSHAKE, fin, sizeof(fin))) goto bad;

        traffic_keys(c_ap, t->ckey, t->civ); t->cseq = 0;
        traffic_keys(s_ap, t->skey, t->siv); t->sseq = 0;
    }
    memset(priv, 0, sizeof(priv));
    return t;

bad:
    memset(priv, 0, sizeof(priv));
    tls_free(t);
    return 0;
}

/* ---------------- application data ---------------- */

int tls_send(tls_t *t, const void *data, size_t len) {
    const uint8_t *p = data;
    size_t left = len;
    if (t->closed) return fail("connection is closed");
    while (left) {
        size_t n = left < 16000 ? left : 16000;
        if (send_record(t, CT_APPDATA, p, n)) return -1;
        p += n; left -= n;
    }
    return (int)len;
}

int tls_recv(tls_t *t, void *buf, size_t max, uint32_t timeout_ticks) {
    for (;;) {
        if (t->plain_off < t->plain_len) {
            size_t n = t->plain_len - t->plain_off;
            if (n > max) n = max;
            memcpy(buf, t->plain + t->plain_off, n);
            t->plain_off += n;
            return (int)n;
        }
        if (t->closed) return 0;
        int r = recv_record(t, timeout_ticks);
        if (r == -2) return -2;
        if (r) return -1;
        t->plain_off = t->plain_len;                           /* only application data is kept */
        if (t->plain_type == CT_APPDATA) { t->plain_off = 0; continue; }
        if (t->plain_type == CT_ALERT) {
            t->closed = 1;
            if (t->plain_len >= 2 && t->plain[1] == 0) return 0;      /* close_notify */
            last_error = t->plain_len >= 2 ? alert_text(t->plain[1]) : "alert from server";
            return -1;
        }
        if (t->plain_type == CT_HANDSHAKE) {
            if (t->plain_len && t->plain[0] == 24) { fail("key update is not supported"); return -1; }
            continue;                                             /* session tickets and the like */
        }
        fail("unexpected record type");
        return -1;
    }
}

void tls_close(tls_t *t) {
    if (!t) return;
    if (!t->closed && t->tx_enc) {
        static const uint8_t alert[2] = { 1, 0 };                 /* warning: close_notify */
        send_record(t, CT_ALERT, alert, 2);
    }
    memset(t, 0, sizeof(*t));
    tls_free(t);
}
