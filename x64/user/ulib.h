/* Tiny user-mode runtime for BrackOS test programs: syscall wrappers and
 * a few print helpers. Linux-compatible syscall numbers. */
#ifndef ULIB_H
#define ULIB_H

typedef unsigned long size_t;

static inline long sys6(long n, long a, long b, long c, long d, long e, long f) {
    long ret;
    register long r10 __asm__("r10") = d;
    register long r8  __asm__("r8")  = e;
    register long r9  __asm__("r9")  = f;
    __asm__ volatile("syscall" : "=a"(ret)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}
#define sys0(n)          sys6(n, 0, 0, 0, 0, 0, 0)
#define sys1(n, a)       sys6(n, (long)(a), 0, 0, 0, 0, 0)
#define sys2(n, a, b)    sys6(n, (long)(a), (long)(b), 0, 0, 0, 0)
#define sys3(n, a, b, c) sys6(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)

#define SYS_read 0
#define SYS_write 1
#define SYS_mmap 9
#define SYS_munmap 11
#define SYS_brk 12
#define SYS_sched_yield 24
#define SYS_nanosleep 35
#define SYS_getpid 39
#define SYS_fork 57
#define SYS_execve 59
#define SYS_exit 60
#define SYS_wait4 61
#define SYS_getppid 110

static inline long write(int fd, const void *buf, size_t n) { return sys3(SYS_write, fd, buf, n); }
static inline long read(int fd, void *buf, size_t n)        { return sys3(SYS_read, fd, buf, n); }
static inline long getpid(void)  { return sys0(SYS_getpid); }
static inline long getppid(void) { return sys0(SYS_getppid); }
static inline long fork(void)    { return sys0(SYS_fork); }
static inline void yield(void)   { sys0(SYS_sched_yield); }
static inline long execve(const char *p, char *const a[], char *const e[]) { return sys3(SYS_execve, p, a, e); }
static inline long wait4(long pid, int *st, int opt) { return sys6(SYS_wait4, pid, (long)st, opt, 0, 0, 0); }
static inline void _exit(int code) { for (;;) sys1(SYS_exit, code); }
static inline long brk(void *p) { return sys1(SYS_brk, p); }
static inline void msleep(long ms) {
    long ts[2] = { ms / 1000, (ms % 1000) * 1000000L };
    sys2(SYS_nanosleep, ts, 0);
}

static inline size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static inline void puts_(const char *s) { write(1, s, slen(s)); }
static inline void put_num(long v) {
    char buf[24]; int i = 23; buf[i] = 0;
    int neg = v < 0; unsigned long u = neg ? -(unsigned long)v : (unsigned long)v;
    do { buf[--i] = '0' + (u % 10); u /= 10; } while (u);
    if (neg) buf[--i] = '-';
    puts_(&buf[i]);
}

int main(int argc, char **argv);

/* Entry point: the kernel leaves argc at the top of the stack, then argv */
__asm__(".global _start\n"
        "_start:\n"
        "    xor %ebp, %ebp\n"
        "    mov (%rsp), %rdi\n"
        "    lea 8(%rsp), %rsi\n"
        "    and $-16, %rsp\n"
        "    call user_main\n");
__attribute__((used)) static void user_main(long argc, char **argv) {
    _exit(main((int)argc, argv));
}

#endif
