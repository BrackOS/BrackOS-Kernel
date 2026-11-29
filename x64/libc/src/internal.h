/* libbrack internals. Linux x86-64 system call convention (also used by BrackOS). */
#ifndef LIBC_INTERNAL_H
#define LIBC_INTERNAL_H
#include <stddef.h>
#include <stdint.h>
#include <errno.h>

static inline long __syscall6(long n, long a, long b, long c, long d, long e, long f) {
    long ret;
    register long r10 __asm__("r10") = d;
    register long r8  __asm__("r8")  = e;
    register long r9  __asm__("r9")  = f;
    __asm__ volatile("syscall" : "=a"(ret)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}
#define __sc0(n)                 __syscall6(n, 0, 0, 0, 0, 0, 0)
#define __sc1(n, a)              __syscall6(n, (long)(a), 0, 0, 0, 0, 0)
#define __sc2(n, a, b)           __syscall6(n, (long)(a), (long)(b), 0, 0, 0, 0)
#define __sc3(n, a, b, c)        __syscall6(n, (long)(a), (long)(b), (long)(c), 0, 0, 0)
#define __sc4(n, a, b, c, d)     __syscall6(n, (long)(a), (long)(b), (long)(c), (long)(d), 0, 0)

/* Turn a raw result (negative errno on failure) into the C convention */
static inline long __ret(long r) {
    if ((unsigned long)r > (unsigned long)-4096L) { errno = (int)-r; return -1; }
    return r;
}

#define SYS_read 0
#define SYS_write 1
#define SYS_open 2
#define SYS_close 3
#define SYS_stat 4
#define SYS_fstat 5
#define SYS_lstat 6
#define SYS_lseek 8
#define SYS_mmap 9
#define SYS_munmap 11
#define SYS_brk 12
#define SYS_sigaction 13
#define SYS_ioctl 16
#define SYS_sched_yield 24
#define SYS_nanosleep 35
#define SYS_getpid 39
#define SYS_fork 57
#define SYS_execve 59
#define SYS_exit 60
#define SYS_wait4 61
#define SYS_kill 62
#define SYS_uname 63
#define SYS_fcntl 72
#define SYS_ftruncate 77
#define SYS_getcwd 79
#define SYS_chdir 80
#define SYS_rename 82
#define SYS_mkdir 83
#define SYS_rmdir 84
#define SYS_unlink 87
#define SYS_readlink 89
#define SYS_umask 95
#define SYS_gettimeofday 96
#define SYS_getuid 102
#define SYS_getgid 104
#define SYS_geteuid 107
#define SYS_getegid 108
#define SYS_getppid 110
#define SYS_getdents64 217
#define SYS_clock_gettime 228
#define SYS_clock_getres 229
#define SYS_exit_group 231
#define SYS_getrandom 318
#define SYS_fetch 500
#define SYS_input_poll 501

/* stdio */
struct __FILE {
    int fd;
    int flags;                  /* F_* below */
    int bufmode;                /* _IOFBF / _IOLBF / _IONBF */
    unsigned char *buf;         /* buffer, or NULL until first use */
    size_t bufsize;
    size_t rpos, rend;          /* read window inside buf */
    size_t wpos;                /* pending bytes to write */
    int ungot;                  /* pushed-back char or -1 */
    int own_buf;
    struct __FILE *next;
    int is_mem;                 /* unused: reserved */
};
#define F_READ   1
#define F_WRITE  2
#define F_APPEND 4
#define F_EOF    8
#define F_ERR    16
#define F_STATIC 32             /* stdin/stdout/stderr: never freed */
#define F_LASTW  64             /* last operation was a write */

void __stdio_flush_all(void);
void __stdio_init(void);
int  __fmt_float(char *out, size_t cap, double v, char conv, int prec, int alt);   /* helper for printf */
#endif
