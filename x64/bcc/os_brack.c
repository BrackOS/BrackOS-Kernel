/* Platform layer for running bcc as a BrackOS user program (/bin/cc).
 * Only Linux-style syscalls are used, so this also runs on a Linux x86-64 host. */
#include "bcc.h"

#ifdef BCC_SELFHOST
static long sys6(long n, long a, long b, long c, long d, long e, long f) { return __syscall(n, a, b, c, d, e, f); }
#else
static long sys6(long n, long a, long b, long c, long d, long e, long f) {
    long ret;
    register long r10 __asm__("r10") = d;
    register long r8  __asm__("r8")  = e;
    register long r9  __asm__("r9")  = f;
    __asm__ volatile("syscall" : "=a"(ret)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}
#endif

#define SYS_read   0
#define SYS_write  1
#define SYS_open   2
#define SYS_close  3
#define SYS_mmap   9
#define SYS_exit_group 231

static int is_err(long r) { return (unsigned long)r > (unsigned long)-4096L; }

void *os_alloc(size_t n) {
    n = (n + 4095) & ~(size_t)4095;
    long r = sys6(SYS_mmap, 0, (long)n, 3 /* read+write */, 0x22 /* private + anonymous */, -1, 0);
    return is_err(r) ? 0 : (void *)r;                       /* fresh pages are zero */
}

char *os_read_file(const char *path, size_t *len) {
    long fd = sys6(SYS_open, (long)path, 0, 0, 0, 0, 0);
    if (is_err(fd)) return 0;
    size_t cap = 65536, n = 0;
    char *buf = os_alloc(cap);
    if (!buf) { sys6(SYS_close, fd, 0, 0, 0, 0, 0); return 0; }
    for (;;) {
        if (n + 1 >= cap) {
            char *bigger = os_alloc(cap * 2);
            if (!bigger) { sys6(SYS_close, fd, 0, 0, 0, 0, 0); return 0; }
            memcpy(bigger, buf, n);
            buf = bigger;
            cap *= 2;
        }
        long r = sys6(SYS_read, fd, (long)(buf + n), (long)(cap - n - 1), 0, 0, 0);
        if (r < 0) { sys6(SYS_close, fd, 0, 0, 0, 0, 0); return 0; }
        if (r == 0) break;
        n += (size_t)r;
    }
    sys6(SYS_close, fd, 0, 0, 0, 0, 0);
    buf[n] = 0;
    if (len) *len = n;
    return buf;
}

int os_write_file(const char *path, const void *d, size_t n) {
    long fd = sys6(SYS_open, (long)path, 0x241 /* write, create, truncate */, 0755, 0, 0, 0);
    if (is_err(fd)) return -1;
    const char *p = d;
    while (n) {
        long r = sys6(SYS_write, fd, (long)p, (long)n, 0, 0, 0);
        if (r <= 0) { sys6(SYS_close, fd, 0, 0, 0, 0, 0); return -1; }
        p += r;
        n -= (size_t)r;
    }
    sys6(SYS_close, fd, 0, 0, 0, 0, 0);
    return 0;
}

void os_write_err(const char *s, size_t n) { sys6(SYS_write, 2, (long)s, (long)n, 0, 0, 0); }
void os_exit(int code) { for (;;) sys6(SYS_exit_group, code, 0, 0, 0, 0, 0); }

int bcc_main(int argc, char **argv);

#ifdef BCC_SELFHOST
int main(int argc, char **argv) { return bcc_main(argc, argv); }
#else
/* Entry point: the kernel leaves argc at the top of the stack, then argv */
__attribute__((used)) static void user_main(long argc, char **argv) { os_exit(bcc_main((int)argc, argv)); }
/* BrackOS gives user programs a 64 KB stack; the compiler recurses deeply on nested code, so it
 * maps itself a 4 MB stack first (and keeps the original one if that fails). */
__asm__(".global _start\n"
        "_start:\n"
        "    xor %ebp, %ebp\n"
        "    mov (%rsp), %rbx\n"
        "    lea 8(%rsp), %r12\n"
        "    mov $9, %eax\n"                 /* mmap(0, 4 MB, read+write, private+anonymous, -1, 0) */
        "    xor %edi, %edi\n"
        "    mov $0x400000, %esi\n"
        "    mov $3, %edx\n"
        "    mov $0x22, %r10d\n"
        "    mov $-1, %r8\n"
        "    xor %r9d, %r9d\n"
        "    syscall\n"
        "    cmp $-4096, %rax\n"
        "    ja 1f\n"
        "    lea 0x400000(%rax), %rsp\n"
        "1:  and $-16, %rsp\n"
        "    mov %rbx, %rdi\n"
        "    mov %r12, %rsi\n"
        "    call user_main\n");
#endif
