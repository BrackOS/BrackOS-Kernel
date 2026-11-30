#include "bcc.h"
#include <stdarg.h>

static char *arena_cur;
static size_t arena_left;

void *xalloc(size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (n > arena_left) {
        size_t chunk = n > (1u << 20) ? n : (1u << 20);
        arena_cur = os_alloc(chunk);
        if (!arena_cur) fatal("out of memory");
        arena_left = chunk;
    }
    void *p = arena_cur;
    arena_cur += n;
    arena_left -= n;
    return p;
}

char *xstrndup(const char *s, size_t n) {
    char *p = xalloc(n + 1);
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static size_t put_str(char *out, size_t pos, size_t cap, const char *s) {
    while (*s && pos + 1 < cap) out[pos++] = *s++;
    return pos;
}

static size_t vformat(char *out, size_t cap, const char *fmt, va_list ap) {
    size_t pos = 0;
    for (; *fmt && pos + 1 < cap; fmt++) {
        if (*fmt != '%') { out[pos++] = *fmt; continue; }
        fmt++;
        int is_long = 0;
        if (*fmt == 'l') { is_long = 1; fmt++; }
        if (*fmt == 's') {
            const char *s = va_arg(ap, const char *);
            pos = put_str(out, pos, cap, s ? s : "(null)");
        } else if (*fmt == 'd') {
            long v = is_long ? va_arg(ap, long) : va_arg(ap, int);
            char tmp[24];
            int i = 23;
            tmp[i] = 0;
            unsigned long u = v < 0 ? 0 - (unsigned long)v : (unsigned long)v;
            do { tmp[--i] = (char)('0' + u % 10); u /= 10; } while (u);
            if (v < 0) tmp[--i] = '-';
            pos = put_str(out, pos, cap, tmp + i);
        } else if (*fmt == 'c') {
            out[pos++] = (char)va_arg(ap, int);
        } else if (*fmt == '%') {
            out[pos++] = '%';
        }
    }
    out[pos] = 0;
    return pos;
}

char *xformat(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    size_t n = vformat(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return xstrndup(buf, n);
}

void fatal(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    size_t n = vformat(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    os_write_err("bcc: ", 5);
    buf[n++] = '\n';
    os_write_err(buf, n);
    os_exit(1);
}

void error_at(const char *file, int line, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    size_t n = vformat(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    char head[160];
    size_t h = 0;
    h = put_str(head, h, sizeof(head), file ? file : "?");
    h = put_str(head, h, sizeof(head), ":");
    char num[16];
    int i = 15;
    num[i] = 0;
    int v = line;
    do { num[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    h = put_str(head, h, sizeof(head), num + i);
    h = put_str(head, h, sizeof(head), ": error: ");
    os_write_err(head, h);
    buf[n++] = '\n';
    os_write_err(buf, n);
    os_exit(1);
}

void buf_put(Buf *b, const void *d, size_t n) {
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->len + n) cap *= 2;
        uint8_t *p = os_alloc(cap);
        if (!p) fatal("out of memory");
        if (b->len) memcpy(p, b->p, b->len);
        b->p = p;
        b->cap = cap;
    }
    if (n) memcpy(b->p + b->len, d, n);
    b->len += n;
}

void buf_byte(Buf *b, int v) { uint8_t c = (uint8_t)v; buf_put(b, &c, 1); }
