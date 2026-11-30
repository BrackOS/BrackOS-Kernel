/* printf engine. Floating-point output is exact (big-number digit generation, round-half-even),
 * so results match glibc digit for digit. */
#include "internal.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <limits.h>
#include <stdlib.h>

typedef struct out {
    void (*emit)(struct out *, const char *, size_t);
    size_t total;                       /* characters produced (what printf returns) */
    char *buf; size_t cap, len;         /* snprintf target */
    FILE *file;                         /* vfprintf target */
    int fd;                             /* vdprintf target */
    char chunk[256]; size_t clen;
    int error;
} out_t;

static void emit_buf(out_t *o, const char *s, size_t n) {
    if (o->cap) {
        size_t room = o->cap - 1 > o->len ? o->cap - 1 - o->len : 0;
        size_t c = n < room ? n : room;
        memcpy(o->buf + o->len, s, c);
        o->len += c;
    }
}
static void emit_file(out_t *o, const char *s, size_t n) { if (fwrite(s, 1, n, o->file) != n) o->error = 1; }
static void fd_flush(out_t *o) {
    size_t off = 0;
    while (off < o->clen) {
        long r = __sc3(SYS_write, o->fd, o->chunk + off, o->clen - off);
        if (r <= 0) { o->error = 1; break; }
        off += (size_t)r;
    }
    o->clen = 0;
}
static void emit_fd(out_t *o, const char *s, size_t n) {
    while (n) {
        size_t c = sizeof(o->chunk) - o->clen;
        if (c > n) c = n;
        memcpy(o->chunk + o->clen, s, c);
        o->clen += c; s += c; n -= c;
        if (o->clen == sizeof(o->chunk)) fd_flush(o);
    }
}
static void put(out_t *o, const char *s, size_t n) { if (n) { o->emit(o, s, n); o->total += n; } }
static void pad(out_t *o, char c, int n) {
    char tmp[32];
    memset(tmp, c, sizeof(tmp));
    while (n > 0) { int k = n > 32 ? 32 : n; put(o, tmp, (size_t)k); n -= k; }
}

/* ---- exact decimal expansion of a double ---- */
#define LIMB_BASE 1000000000U
#define MAX_LIMBS 96

static void big_mul(uint32_t *l, int *n, uint32_t m) {
    uint64_t carry = 0;
    for (int i = 0; i < *n; i++) {
        uint64_t v = (uint64_t)l[i] * m + carry;
        l[i] = (uint32_t)(v % LIMB_BASE);
        carry = v / LIMB_BASE;
    }
    while (carry) { l[(*n)++] = (uint32_t)(carry % LIMB_BASE); carry /= LIMB_BASE; }
}

/* v > 0, finite. Fills digs (no terminating NUL) and returns the count; value = 0.DIGITS * 10^*dp */
static int exact_digits(double v, char *digs, int *dp) {
    uint64_t bits;
    memcpy(&bits, &v, 8);
    int be = (int)((bits >> 52) & 0x7FF);
    uint64_t mant = bits & ((1ULL << 52) - 1);
    int e2;
    if (be == 0) e2 = -1074; else { mant |= 1ULL << 52; e2 = be - 1075; }

    uint32_t limb[MAX_LIMBS];
    int n = 0;
    uint64_t m = mant;
    while (m) { limb[n++] = (uint32_t)(m % LIMB_BASE); m /= LIMB_BASE; }
    int dec_shift = 0;                                  /* extra decimal exponent from 10^e2 */
    if (e2 >= 0) {
        while (e2 >= 29) { big_mul(limb, &n, 1U << 29); e2 -= 29; }
        if (e2) big_mul(limb, &n, 1U << e2);
    } else {
        int k = -e2;
        dec_shift = e2;                                 /* value = N * 10^e2 */
        while (k >= 13) { big_mul(limb, &n, 1220703125U); k -= 13; }   /* 5^13 */
        uint32_t f = 1;
        while (k--) f *= 5;
        if (f > 1) big_mul(limb, &n, f);
    }
    int nd = 0;
    char tmp[9];
    for (int i = n - 1; i >= 0; i--) {
        uint32_t x = limb[i];
        for (int j = 8; j >= 0; j--) { tmp[j] = (char)('0' + x % 10); x /= 10; }
        int start = 0;
        if (i == n - 1) while (start < 8 && tmp[start] == '0') start++;
        for (int j = start; j < 9; j++) digs[nd++] = tmp[j];
    }
    *dp = nd + dec_shift;
    while (nd > 1 && digs[nd - 1] == '0') nd--;
    return nd;
}

/* Round the digit string to `keep` digits (half to even on exact ties). May bump *dp on carry. */
static void round_digits(char *d, int *nd, int *dp, int keep) {
    if (keep >= *nd) return;
    if (keep < 0) { *nd = 0; return; }
    int up = 0;
    if (d[keep] > '5') up = 1;
    else if (d[keep] == '5') {
        int rest = 0;
        for (int i = keep + 1; i < *nd; i++) if (d[i] != '0') { rest = 1; break; }
        up = rest || (keep > 0 && ((d[keep - 1] - '0') & 1));
    }
    *nd = keep;
    if (!up) return;
    int i = keep - 1;
    while (i >= 0 && d[i] == '9') i--;
    if (i < 0) { d[0] = '1'; *nd = 1; (*dp)++; return; }
    d[i]++;
    *nd = i + 1;
}

static int dig(const char *d, int nd, int i) { return (i >= 0 && i < nd) ? d[i] : '0'; }

/* Build the text of |v| for conversion conv (e E f F g G) into out; returns length */
static int fmt_float_body(char *out, double v, char conv, int prec, int alt) {
    char d[800];
    int nd, dp;
    if (v == 0) { d[0] = '0'; nd = 1; dp = 1; }
    else nd = exact_digits(v, d, &dp);
    int upper = (conv == 'E' || conv == 'G' || conv == 'F');
    char lc = (char)(conv | 0x20);
    int len = 0;
    int use_e = (lc == 'e');

    if (lc == 'g') {
        int P = prec < 0 ? 6 : (prec == 0 ? 1 : prec);
        char d2[800]; memcpy(d2, d, (size_t)nd);
        int nd2 = nd, dp2 = dp;
        if (v != 0) round_digits(d2, &nd2, &dp2, P);
        int X = (v == 0) ? 0 : dp2 - 1;
        if (X < -4 || X >= P) { use_e = 1; prec = P - 1; }
        else { use_e = 0; prec = P - 1 - X; }
        lc = 'g';
    } else if (prec < 0) prec = 6;
    int strip = (lc == 'g') && !alt;

    if (use_e) {
        int keep = prec + 1;
        if (v != 0) round_digits(d, &nd, &dp, keep);
        int ex = (v == 0) ? 0 : dp - 1;
        out[len++] = (char)dig(d, nd, 0);
        int last = prec;
        if (strip) { while (last > 0 && dig(d, nd, last) == '0') last--; }
        if (last > 0 || alt) out[len++] = '.';
        for (int i = 1; i <= last; i++) out[len++] = (char)dig(d, nd, i);
        out[len++] = upper ? 'E' : 'e';
        out[len++] = ex < 0 ? '-' : '+';
        if (ex < 0) ex = -ex;
        if (ex >= 100) out[len++] = (char)('0' + ex / 100);
        out[len++] = (char)('0' + (ex / 10) % 10);
        out[len++] = (char)('0' + ex % 10);
    } else {
        if (v != 0) round_digits(d, &nd, &dp, dp + prec);
        if (nd == 0) { d[0] = '0'; nd = 1; dp = 1; }    /* rounded away to nothing */
        int ip = dp > 0 ? dp : 1;
        for (int i = 0; i < ip; i++) out[len++] = dp > 0 ? (char)dig(d, nd, i) : '0';
        int last = prec;
        if (strip) { while (last > 0 && dig(d, nd, dp + last - 1) == '0') last--; }
        if (last > 0 || alt) out[len++] = '.';
        for (int i = 0; i < last; i++) out[len++] = (char)dig(d, nd, dp + i);
    }
    return len;
}

static int fmt_hexfloat(char *out, double v, int prec, int upper) {
    uint64_t bits;
    memcpy(&bits, &v, 8);
    int be = (int)((bits >> 52) & 0x7FF);
    uint64_t mant = bits & ((1ULL << 52) - 1);
    int e = be - 1023, lead = 1;
    if (be == 0) { if (mant == 0) { e = 0; lead = 0; } else { e = -1022; lead = 0; } }
    if (prec >= 0 && prec < 13) {                        /* round the fraction to prec hex digits */
        int shift = (13 - prec) * 4;
        uint64_t full = ((uint64_t)lead << 52) | mant, half = 1ULL << (shift - 1), rem = full & ((1ULL << shift) - 1);
        full >>= shift;
        if (rem > half || (rem == half && (full & 1))) full++;
        full <<= shift;
        lead = (int)(full >> 52);
        mant = full & ((1ULL << 52) - 1);
        if (lead > 1) { lead = 1; e++; }
    }
    const char *hx = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int len = 0;
    out[len++] = '0'; out[len++] = upper ? 'X' : 'x';
    out[len++] = (char)('0' + lead);
    int nd = 13;
    char fr[13];
    for (int i = 0; i < 13; i++) fr[i] = hx[(mant >> (48 - 4 * i)) & 15];
    if (prec < 0) { while (nd > 0 && fr[nd - 1] == '0') nd--; } else nd = prec;
    if (nd > 0) { out[len++] = '.'; for (int i = 0; i < nd; i++) out[len++] = i < 13 ? fr[i] : '0'; }
    out[len++] = upper ? 'P' : 'p';
    out[len++] = e < 0 ? '-' : '+';
    if (e < 0) e = -e;
    char t[8]; int tl = 0;
    do { t[tl++] = (char)('0' + e % 10); e /= 10; } while (e);
    while (tl) out[len++] = t[--tl];
    return len;
}

#define FL_MINUS 1
#define FL_PLUS  2
#define FL_SPACE 4
#define FL_ALT   8
#define FL_ZERO  16

static void emit_field(out_t *o, const char *sign, const char *prefix, const char *body, size_t bl, int width, int flags, int zero_ok) {
    size_t sl = strlen(sign) + strlen(prefix);
    int padn = width - (int)(sl + bl);
    if (padn < 0) padn = 0;
    if (!(flags & FL_MINUS) && !((flags & FL_ZERO) && zero_ok)) pad(o, ' ', padn);
    put(o, sign, strlen(sign));
    put(o, prefix, strlen(prefix));
    if (!(flags & FL_MINUS) && (flags & FL_ZERO) && zero_ok) pad(o, '0', padn);
    put(o, body, bl);
    if (flags & FL_MINUS) pad(o, ' ', padn);
}

static int vformat(out_t *o, const char *fmt, va_list ap) {
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            const char *q = p;
            while (*q && *q != '%') q++;
            put(o, p, (size_t)(q - p));
            p = q - 1;
            continue;
        }
        p++;
        int flags = 0, width = 0, prec = -1;
        for (;; p++) {
            if (*p == '-') flags |= FL_MINUS; else if (*p == '+') flags |= FL_PLUS; else if (*p == ' ') flags |= FL_SPACE;
            else if (*p == '#') flags |= FL_ALT; else if (*p == '0') flags |= FL_ZERO; else break;
        }
        if (*p == '*') { width = va_arg(ap, int); if (width < 0) { flags |= FL_MINUS; width = -width; } p++; }
        else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        if (*p == '.') {
            p++; prec = 0;
            if (*p == '*') { prec = va_arg(ap, int); p++; }
            else while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0');
        }
        int lng = 0;                                    /* -2 hh, -1 h, 1 l, 2 ll/j/z/t, 3 L */
        for (;; p++) {
            if (*p == 'h') lng = lng == -1 ? -2 : -1;
            else if (*p == 'l') lng = lng == 1 ? 2 : 1;
            else if (*p == 'z' || *p == 'j' || *p == 't') lng = 2;
            else if (*p == 'L') lng = 3;
            else break;
        }
        char conv = *p;
        if (!conv) break;
        char numbuf[80];
        char fbuf[2300];

        switch (conv) {
        case '%': put(o, "%", 1); break;
        case 'c': {
            char c = (char)va_arg(ap, int);
            emit_field(o, "", "", &c, 1, width, flags & ~FL_ZERO, 0);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t l = prec < 0 ? strlen(s) : strnlen(s, (size_t)prec);
            emit_field(o, "", "", s, l, width, flags & ~FL_ZERO, 0);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            if (!v) { emit_field(o, "", "", "(nil)", 5, width, flags & ~FL_ZERO, 0); break; }   /* same as glibc */
            int l = 0;
            char t[24];
            do { t[l++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v);
            int n = 0;
            while (l) numbuf[n++] = t[--l];
            emit_field(o, "", "0x", numbuf, (size_t)n, width, flags & ~FL_ZERO, 0);
            break;
        }
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': {
            unsigned long long v;
            int neg = 0, sgn = (conv == 'd' || conv == 'i');
            if (sgn) {
                long long s = lng >= 1 ? (lng == 1 ? va_arg(ap, long) : va_arg(ap, long long)) : va_arg(ap, int);
                if (lng == -1) s = (short)s; else if (lng == -2) s = (signed char)s;
                if (s < 0) { neg = 1; v = 0 - (unsigned long long)s; } else v = (unsigned long long)s;
            } else {
                v = lng >= 1 ? (lng == 1 ? va_arg(ap, unsigned long) : va_arg(ap, unsigned long long)) : va_arg(ap, unsigned);
                if (lng == -1) v = (unsigned short)v; else if (lng == -2) v = (unsigned char)v;
            }
            int was_zero = (v == 0);
            unsigned base = (conv == 'd' || conv == 'i' || conv == 'u') ? 10 : (conv == 'o' ? 8 : 16);
            const char *digs = conv == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            char t[70]; int l = 0;
            if (!(v == 0 && prec == 0)) do { t[l++] = digs[v % base]; v /= base; } while (v);
            int n = 0;
            if (conv == 'o' && (flags & FL_ALT) && (l == 0 || t[l - 1] != '0')) t[l++] = '0';
            int zeros = prec > l ? prec - l : 0;
            for (int i = 0; i < zeros; i++) numbuf[n++] = '0';
            while (l) numbuf[n++] = t[--l];
            const char *sign = neg ? "-" : (sgn && (flags & FL_PLUS)) ? "+" : (sgn && (flags & FL_SPACE)) ? " " : "";
            const char *prefix = "";
            if ((conv == 'x' || conv == 'X') && (flags & FL_ALT) && !was_zero) prefix = conv == 'x' ? "0x" : "0X";
            emit_field(o, sign, prefix, numbuf, (size_t)n, width, flags, prec < 0);
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            double v = lng == 3 ? (double)va_arg(ap, long double) : va_arg(ap, double);
            int neg = __builtin_signbit(v) != 0;
            if (neg) v = -v;
            const char *sign = neg ? "-" : (flags & FL_PLUS) ? "+" : (flags & FL_SPACE) ? " " : "";
            int up = (conv < 'a');
            if (v != v) emit_field(o, sign, "", up ? "NAN" : "nan", 3, width, flags, 0);
            else if (__builtin_isinf(v)) emit_field(o, sign, "", up ? "INF" : "inf", 3, width, flags, 0);
            else {
                int pr = prec > 1000 ? 1000 : prec;
                int l = (conv == 'a' || conv == 'A') ? fmt_hexfloat(fbuf, v, pr, up)
                                                      : fmt_float_body(fbuf, v, conv, pr, (flags & FL_ALT) != 0);
                if (conv == 'a' || conv == 'A') {       /* the 0x prefix goes before zero padding */
                    emit_field(o, sign, up ? "0X" : "0x", fbuf + 2, (size_t)l - 2, width, flags, 1);
                } else emit_field(o, sign, "", fbuf, (size_t)l, width, flags, 1);
            }
            break;
        }
        case 'n': {
            int *np = va_arg(ap, int *);
            if (np) *np = (int)o->total;
            break;
        }
        default: {                                       /* unknown conversion: print it literally */
            char c[2] = { '%', conv };
            put(o, c, 2);
        }
        }
    }
    return (int)o->total;
}

int vsnprintf(char *s, size_t n, const char *fmt, va_list ap) {
    out_t o;
    memset(&o, 0, sizeof(o));
    o.emit = emit_buf; o.buf = s; o.cap = n;
    int r = vformat(&o, fmt, ap);
    if (n) s[o.len < n ? o.len : n - 1] = 0;
    return r;
}
int vsprintf(char *s, const char *fmt, va_list ap) { return vsnprintf(s, (size_t)INT_MAX, fmt, ap); }
int vfprintf(FILE *f, const char *fmt, va_list ap) {
    out_t o;
    memset(&o, 0, sizeof(o));
    o.emit = emit_file; o.file = f;
    int r = vformat(&o, fmt, ap);
    return o.error ? -1 : r;
}
int vdprintf(int fd, const char *fmt, va_list ap) {
    out_t o;
    memset(&o, 0, sizeof(o));
    o.emit = emit_fd; o.fd = fd;
    int r = vformat(&o, fmt, ap);
    fd_flush(&o);
    return o.error ? -1 : r;
}
int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }
int printf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfprintf(stdout, fmt, ap); va_end(ap); return r; }
int fprintf(FILE *f, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfprintf(f, fmt, ap); va_end(ap); return r; }
int dprintf(int fd, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vdprintf(fd, fmt, ap); va_end(ap); return r; }
int sprintf(char *s, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vsnprintf(s, (size_t)INT_MAX, fmt, ap); va_end(ap); return r; }
int snprintf(char *s, size_t n, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vsnprintf(s, n, fmt, ap); va_end(ap); return r; }
