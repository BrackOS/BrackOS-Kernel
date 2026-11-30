/* BrackOS C runtime, compiled together with every program that includes a standard header.
 * Written in the C subset bcc understands; talks to the kernel through __syscall(). */
#ifndef _BRACKRT_H
#define _BRACKRT_H

typedef unsigned long size_t;
typedef long ssize_t;
typedef long ptrdiff_t;
typedef long intptr_t;
typedef unsigned long uintptr_t;
typedef signed char int8_t;
typedef unsigned char uint8_t;
typedef short int16_t;
typedef unsigned short uint16_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef long int64_t;
typedef unsigned long uint64_t;
typedef long off_t;
typedef int pid_t;

#define NULL ((void *)0)
#define bool _Bool
#define true 1
#define false 0
#define EOF (-1)
#define CHAR_BIT 8
#define INT_MAX 2147483647
#define INT_MIN (-2147483647 - 1)
#define UINT_MAX 4294967295u
#define LONG_MAX 9223372036854775807L
#define LONG_MIN (-9223372036854775807L - 1)
#define ULONG_MAX 18446744073709551615UL
#define SIZE_MAX ULONG_MAX
#define INT64_MAX LONG_MAX
#define INT64_MIN LONG_MIN
#define UINT64_MAX ULONG_MAX
#define INT32_MAX INT_MAX
#define INT32_MIN INT_MIN
#define INT8_MAX 127
#define INT16_MAX 32767
#define UINT8_MAX 255
#define UINT16_MAX 65535
#define UINT32_MAX UINT_MAX
#define RAND_MAX 2147483647
#define offsetof(t, m) ((size_t)&((t *)0)->m)

#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0x40
#define O_TRUNC 0x200
#define O_APPEND 0x400
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

/* ---- varargs: every argument occupies one 8-byte stack slot ---- */
typedef char *va_list;
#define va_start(ap, last) ((ap) = (char *)&(last) + 8)
#define va_arg(ap, type) (*(type *)(((ap) += 8) - 8))
#define va_end(ap) ((void)0)
#define va_copy(d, s) ((d) = (s))

/* ---- system calls ---- */
ssize_t write(int fd, const void *buf, size_t n) { return __syscall(1, fd, (long)buf, n); }
ssize_t read(int fd, void *buf, size_t n) { return __syscall(0, fd, (long)buf, n); }
int open(const char *path, int flags, int mode) { return __syscall(2, (long)path, flags, mode); }
int close(int fd) { return __syscall(3, fd); }
off_t lseek(int fd, off_t off, int whence) { return __syscall(8, fd, off, whence); }
int unlink(const char *path) { return __syscall(87, (long)path); }
int rename(const char *oldpath, const char *newpath) { return __syscall(82, (long)oldpath, (long)newpath); }
int mkdir(const char *path, int mode) { return __syscall(83, (long)path, mode); }
int rmdir(const char *path) { return __syscall(84, (long)path); }
int chdir(const char *path) { return __syscall(80, (long)path); }
char *getcwd(char *buf, size_t n) { return __syscall(79, (long)buf, n) < 0 ? 0 : buf; }
int getpid(void) { return __syscall(39); }
int getppid(void) { return __syscall(110); }
int fork(void) { return __syscall(57); }
int execve(const char *path, char **argv, char **envp) { return __syscall(59, (long)path, (long)argv, (long)envp); }
int waitpid(int pid, int *status, int options) { return __syscall(61, pid, (long)status, options, 0); }
int wait(int *status) { return __syscall(61, -1, (long)status, 0, 0); }
void sched_yield(void) { __syscall(24); }
void exit(int code) { for (;;) __syscall(231, code); }
void _exit(int code) { for (;;) __syscall(231, code); }
void abort(void) { exit(134); }

int usleep(unsigned long us) {
    long ts[2];
    ts[0] = us / 1000000;
    ts[1] = (us % 1000000) * 1000;
    return __syscall(35, (long)ts, 0);
}
unsigned int sleep(unsigned int s) { usleep((unsigned long)s * 1000000); return 0; }

/* ---- character classes ---- */
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isalpha(int c) { return isupper(c) || islower(c); }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isprint(int c) { return c >= 32 && c < 127; }
int ispunct(int c) { return isprint(c) && !isalnum(c) && c != ' '; }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

/* ---- memory and strings ---- */
void *memcpy(void *dst, const void *src, size_t n) {
    char *d = dst; const char *s = src;
    while (n--) *d++ = *s++;
    return dst;
}
void *memmove(void *dst, const void *src, size_t n) {
    char *d = dst; const char *s = src;
    if (d < s) { while (n--) *d++ = *s++; }
    else { d += n; s += n; while (n--) *--d = *--s; }
    return dst;
}
void *memset(void *dst, int c, size_t n) {
    char *d = dst;
    while (n--) *d++ = (char)c;
    return dst;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
void *memchr(const void *p, int c, size_t n) {
    const unsigned char *s = p;
    for (; n; n--, s++) if (*s == (unsigned char)c) return (void *)s;
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }
char *strncpy(char *d, const char *s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
char *strncat(char *d, const char *s, size_t n) {
    char *e = d + strlen(d);
    while (n-- && *s) *e++ = *s++;
    *e = 0;
    return d;
}
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
        if (!*a) return 0;
    }
    return 0;
}
char *strchr(const char *s, int c) {
    for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return 0; }
}
char *strrchr(const char *s, int c) {
    char *last = 0;
    for (;; s++) { if (*s == (char)c) last = (char *)s; if (!*s) return last; }
}
char *strstr(const char *h, const char *n) {
    size_t nl = strlen(n);
    if (!nl) return (char *)h;
    for (; *h; h++) if (!strncmp(h, n, nl)) return (char *)h;
    return 0;
}

/* ---- heap: first fit over a list of blocks that grows with brk ----
 * Every block starts with a 16-byte header; bit 0 of its size marks a free block. */
#define _HDR 16
typedef struct _mb { size_t size; struct _mb *next; } _mb;
static _mb *_mhead, *_mtail;
#define _MB_SIZE(b) ((b)->size & ~(size_t)1)
#define _MB_FREE(b) ((b)->size & 1)

static void *_mb_take(_mb *b, size_t n) {
    size_t have = _MB_SIZE(b);
    if (have >= n + _HDR + 32) {                         /* split off the unused tail */
        _mb *rest = (_mb *)((char *)b + _HDR + n);
        rest->size = (have - n - _HDR) | 1;
        rest->next = b->next;
        b->next = rest;
        if (_mtail == b) _mtail = rest;
        have = n;
    }
    b->size = have;                                      /* in use */
    return (char *)b + _HDR;
}

void *malloc(size_t n) {
    if (n == 0) n = 1;
    n = (n + 15) & ~15UL;
    for (_mb *b = _mhead; b; b = b->next)
        if (_MB_FREE(b) && _MB_SIZE(b) >= n) return _mb_take(b, n);
    size_t chunk = (n + _HDR + 65535) & ~65535UL;
    long cur = __syscall(12, 0);
    long base = (cur + 15) & ~15L;
    long end = __syscall(12, base + (long)chunk);
    if (end < base + (long)chunk) return 0;
    _mb *b = (_mb *)base;
    b->size = (chunk - _HDR) | 1;
    b->next = 0;
    if (_mtail) _mtail->next = b; else _mhead = b;
    _mtail = b;
    return _mb_take(b, n);
}

void free(void *p) {
    if (!p) return;
    _mb *blk = (_mb *)((char *)p - _HDR);
    blk->size |= 1;
    for (_mb *b = _mhead; b; b = b->next) {
        while (_MB_FREE(b) && b->next && _MB_FREE(b->next) && (char *)b + _HDR + _MB_SIZE(b) == (char *)b->next) {
            if (_mtail == b->next) _mtail = b;
            b->size = (_MB_SIZE(b) + _HDR + _MB_SIZE(b->next)) | 1;
            b->next = b->next->next;
        }
    }
}

void *calloc(size_t n, size_t m) {
    void *p = malloc(n * m);
    if (p) memset(p, 0, n * m);
    return p;
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    size_t old = _MB_SIZE((_mb *)((char *)p - _HDR));
    if (n <= old) return p;
    void *q = malloc(n);
    if (!q) return 0;
    memcpy(q, p, old);
    free(p);
    return q;
}

char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

/* ---- numbers ---- */
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }

long strtol(const char *s, char **end, int base) {
    while (isspace(*s)) s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { s += 2; base = 16; }
    else if (base == 0 && s[0] == '0') base = 8;
    else if (base == 0) base = 10;
    unsigned long v = 0;
    for (;; s++) {
        int d;
        if (isdigit(*s)) d = *s - '0';
        else if (isalpha(*s)) d = tolower(*s) - 'a' + 10;
        else break;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = (char *)s;
    return neg ? -(long)v : (long)v;
}
long atol(const char *s) { return strtol(s, 0, 10); }
int atoi(const char *s) { return (int)strtol(s, 0, 10); }

static unsigned long _rand_state = 1;
void srand(unsigned int seed) { _rand_state = seed; }
int rand(void) {
    _rand_state = _rand_state * 6364136223846793005UL + 1442695040888963407UL;
    return (int)((_rand_state >> 33) & 0x7FFFFFFF);
}

static void _swap(char *a, char *b, size_t w) {
    while (w--) { char t = *a; *a++ = *b; *b++ = t; }
}
void qsort(void *base, size_t n, size_t w, int (*cmp)(const void *, const void *)) {
    char *a = base;
    while (n > 1) {
        char *pivot = a + (n / 2) * w;
        _swap(pivot, a + (n - 1) * w, w);
        size_t store = 0;
        for (size_t i = 0; i + 1 < n; i++)
            if (cmp(a + i * w, a + (n - 1) * w) < 0) { _swap(a + i * w, a + store * w, w); store++; }
        _swap(a + store * w, a + (n - 1) * w, w);
        if (store < n - store - 1) { qsort(a, store, w, cmp); a += (store + 1) * w; n -= store + 1; }
        else { qsort(a + (store + 1) * w, n - store - 1, w, cmp); n = store; }
    }
}
void *bsearch(const void *key, const void *base, size_t n, size_t w, int (*cmp)(const void *, const void *)) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int c = cmp(key, (const char *)base + mid * w);
        if (c == 0) return (void *)((const char *)base + mid * w);
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return 0;
}

/* ---- formatted output ---- */
typedef struct { char *buf; size_t cap, len; int fd; char tmp[256]; int ntmp; } _out;

static void _flush(_out *o) {
    if (o->fd >= 0 && o->ntmp) { write(o->fd, o->tmp, o->ntmp); o->ntmp = 0; }
}
static void _put(_out *o, char c) {
    o->len++;
    if (o->fd >= 0) { o->tmp[o->ntmp++] = c; if (o->ntmp == 256) _flush(o); }
    else if (o->len < o->cap) o->buf[o->len - 1] = c;
}
static void _pad(_out *o, int n, char c) { while (n-- > 0) _put(o, c); }

static void _put_num(_out *o, unsigned long v, int base, int upper, int neg, int width, int zero, int left, int prec) {
    char digits[24];
    int n = 0;
    do { int d = v % base; digits[n++] = d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10; v /= base; } while (v);
    int zeros = prec > n ? prec - n : 0;
    int len = n + zeros + (neg ? 1 : 0);
    if (!left && !zero) _pad(o, width - len, ' ');
    if (neg) _put(o, '-');
    if (!left && zero && prec < 0) _pad(o, width - len, '0');
    _pad(o, zeros, '0');
    while (n) _put(o, digits[--n]);
    if (left) _pad(o, width - len, ' ');
}

static void _vformat(_out *o, const char *f, va_list ap) {
    for (; *f; f++) {
        if (*f != '%') { _put(o, *f); continue; }
        f++;
        int left = 0, zero = 0, plus = 0, space = 0;
        for (;; f++) {
            if (*f == '-') left = 1;
            else if (*f == '0') zero = 1;
            else if (*f == '+') plus = 1;
            else if (*f == ' ') space = 1;
            else if (*f == '#') ;
            else break;
        }
        int width = 0, prec = -1;
        if (*f == '*') { width = va_arg(ap, int); if (width < 0) { left = 1; width = -width; } f++; }
        else while (isdigit(*f)) width = width * 10 + (*f++ - '0');
        if (*f == '.') {
            f++;
            prec = 0;
            if (*f == '*') { prec = va_arg(ap, int); f++; }
            else while (isdigit(*f)) prec = prec * 10 + (*f++ - '0');
        }
        int lng = 0;
        while (*f == 'l' || *f == 'z' || *f == 'h' || *f == 'j' || *f == 't') { if (*f == 'l' || *f == 'z' || *f == 'j' || *f == 't') lng = 1; f++; }
        char c = *f;
        if (c == 'd' || c == 'i') {
            long v = lng ? va_arg(ap, long) : va_arg(ap, int);
            int neg = v < 0;
            unsigned long u = neg ? -(unsigned long)v : (unsigned long)v;
            if (!neg && (plus || space)) {
                if (!left && !zero) _pad(o, width - 1 - (u == 0 && prec == 0 ? 0 : 0), ' ');
                _put(o, plus ? '+' : ' ');
                _put_num(o, u, 10, 0, 0, 0, 0, 1, prec);
                if (left) _pad(o, width - 1, ' ');
            } else _put_num(o, u, 10, 0, neg, width, zero, left, prec);
        } else if (c == 'u' || c == 'x' || c == 'X' || c == 'o') {
            unsigned long v = lng ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int);
            _put_num(o, v, c == 'u' ? 10 : c == 'o' ? 8 : 16, c == 'X', 0, width, zero, left, prec);
        } else if (c == 'p') {
            unsigned long v = va_arg(ap, unsigned long);
            _put(o, '0'); _put(o, 'x');
            _put_num(o, v, 16, 0, 0, width > 2 ? width - 2 : 0, zero, left, prec);
        } else if (c == 'c') {
            char ch = (char)va_arg(ap, int);
            if (!left) _pad(o, width - 1, ' ');
            _put(o, ch);
            if (left) _pad(o, width - 1, ' ');
        } else if (c == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int n = 0;
            while (s[n] && (prec < 0 || n < prec)) n++;
            if (!left) _pad(o, width - n, ' ');
            for (int i = 0; i < n; i++) _put(o, s[i]);
            if (left) _pad(o, width - n, ' ');
        } else if (c == '%') {
            _put(o, '%');
        } else if (c == 0) {
            break;
        } else {
            _put(o, '%'); _put(o, c);
        }
    }
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    _out o;
    o.buf = buf; o.cap = cap; o.len = 0; o.fd = -1; o.ntmp = 0;
    _vformat(&o, fmt, ap);
    if (cap) buf[o.len < cap ? o.len : cap - 1] = 0;
    return (int)o.len;
}
int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    return vsnprintf(buf, cap, fmt, ap);
}
int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    return vsnprintf(buf, 1 << 30, fmt, ap);
}
int vdprintf(int fd, const char *fmt, va_list ap) {
    _out o;
    o.buf = 0; o.cap = 0; o.len = 0; o.fd = fd; o.ntmp = 0;
    _vformat(&o, fmt, ap);
    _flush(&o);
    return (int)o.len;
}
int dprintf(int fd, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    return vdprintf(fd, fmt, ap);
}
int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    return vdprintf(1, fmt, ap);
}
int putchar(int c) { char ch = (char)c; write(1, &ch, 1); return c; }
int puts(const char *s) { write(1, s, strlen(s)); write(1, "\n", 1); return 1; }
int getchar(void) { unsigned char c; return read(0, &c, 1) == 1 ? c : EOF; }

typedef struct { int fd; } FILE;
static FILE _stdin_f = { 0 }, _stdout_f = { 1 }, _stderr_f = { 2 };
#define stdin (&_stdin_f)
#define stdout (&_stdout_f)
#define stderr (&_stderr_f)
int fprintf(FILE *f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    return vdprintf(f->fd, fmt, ap);
}
int fputs(const char *s, FILE *f) { write(f->fd, s, strlen(s)); return 1; }
int fputc(int c, FILE *f) { char ch = (char)c; write(f->fd, &ch, 1); return c; }
int fflush(FILE *f) { (void)f; return 0; }

void _assert_fail(const char *expr, const char *file, int line) {
    dprintf(2, "assertion failed: %s (%s:%d)\n", expr, file, line);
    exit(134);
}
#define assert(x) ((x) ? (void)0 : _assert_fail(#x, __FILE__, __LINE__))

#endif
