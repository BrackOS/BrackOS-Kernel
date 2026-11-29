/* POSIX-style wrappers around the BrackOS system calls (Linux x86-64 numbers). */
#include "internal.h"
#include <unistd.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <dirent.h>
#include <termios.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/utsname.h>
#include <sys/random.h>
#include <sys/uio.h>
#include <time.h>

int errno;

ssize_t read(int fd, void *b, size_t n) { return __ret(__sc3(SYS_read, fd, b, n)); }
ssize_t write(int fd, const void *b, size_t n) { return __ret(__sc3(SYS_write, fd, b, n)); }
int open(const char *p, int flags, ...) {
    va_list ap; va_start(ap, flags);
    int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0;
    va_end(ap);
    return (int)__ret(__sc3(SYS_open, p, flags, mode));
}
int creat(const char *p, mode_t m) { return open(p, O_WRONLY | O_CREAT | O_TRUNC, m); }
int close(int fd) { return (int)__ret(__sc1(SYS_close, fd)); }
off_t lseek(int fd, off_t off, int wh) { return __ret(__sc3(SYS_lseek, fd, off, wh)); }
int stat(const char *p, struct stat *st) { return (int)__ret(__sc2(SYS_stat, p, st)); }
int lstat(const char *p, struct stat *st) { return (int)__ret(__sc2(SYS_lstat, p, st)); }
int fstat(int fd, struct stat *st) { return (int)__ret(__sc2(SYS_fstat, fd, st)); }
int unlink(const char *p) { return (int)__ret(__sc1(SYS_unlink, p)); }
int rmdir(const char *p) { return (int)__ret(__sc1(SYS_rmdir, p)); }
int mkdir(const char *p, mode_t m) { return (int)__ret(__sc2(SYS_mkdir, p, m)); }
int rename(const char *a, const char *b) { return (int)__ret(__sc2(SYS_rename, a, b)); }
int chdir(const char *p) { return (int)__ret(__sc1(SYS_chdir, p)); }
ssize_t readlink(const char *p, char *b, size_t n) { return __ret(__sc3(SYS_readlink, p, b, n)); }
int ftruncate(int fd, off_t len) { return (int)__ret(__sc2(SYS_ftruncate, fd, len)); }
int truncate(const char *p, off_t len) {
    int fd = open(p, O_WRONLY);
    if (fd < 0) return -1;
    int r = ftruncate(fd, len);
    close(fd);
    return r;
}
int fsync(int fd) { return (int)__ret(__sc1(74, fd)); }
mode_t umask(mode_t m) { return (mode_t)__sc1(SYS_umask, m); }
int chmod(const char *p, mode_t m) { (void)m; struct stat st; return stat(p, &st); }   /* permissions are not enforced */
char *getcwd(char *b, size_t n) {
    long r = __sc2(SYS_getcwd, b, n);
    if (r < 0) { errno = (int)-r; return NULL; }
    return b;
}
int access(const char *p, int mode) { (void)mode; struct stat st; return stat(p, &st); }
int isatty(int fd) {
    struct termios t;
    if (__sc3(SYS_ioctl, fd, 0x5401, &t) == 0) return 1;
    errno = ENOTTY;
    return 0;
}
int ioctl(int fd, unsigned long req, ...) {
    va_list ap; va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    return (int)__ret(__sc3(SYS_ioctl, fd, req, arg));
}
int fcntl(int fd, int cmd, ...) {
    va_list ap; va_start(ap, cmd);
    long arg = va_arg(ap, long);
    va_end(ap);
    return (int)__ret(__sc3(SYS_fcntl, fd, cmd, arg));
}
ssize_t readv(int fd, const struct iovec *v, int n) { return __ret(__sc3(19, fd, v, n)); }
ssize_t writev(int fd, const struct iovec *v, int n) { return __ret(__sc3(20, fd, v, n)); }
int dup(int fd) { (void)fd; errno = ENOSYS; return -1; }          /* not supported yet: see docs/OS_API.md */
int dup2(int a, int b) { (void)a; (void)b; errno = ENOSYS; return -1; }
int pipe(int f[2]) { (void)f; errno = ENOSYS; return -1; }

pid_t getpid(void) { return (pid_t)__sc0(SYS_getpid); }
pid_t getppid(void) { return (pid_t)__sc0(SYS_getppid); }
uid_t getuid(void) { return 0; }
uid_t geteuid(void) { return 0; }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }
pid_t fork(void) { return (pid_t)__ret(__sc0(SYS_fork)); }
int execve(const char *p, char *const a[], char *const e[]) { return (int)__ret(__sc3(SYS_execve, p, a, e)); }
int execv(const char *p, char *const a[]) { return execve(p, a, environ); }
int execvp(const char *file, char *const argv[]) {
    if (strchr(file, '/')) return execve(file, argv, environ);
    char path[512];
    static const char *dirs[] = { "", "/bin/", "/usr/bin/" };
    int saved = ENOENT;
    for (int i = 0; i < 3; i++) {
        if (strlen(dirs[i]) + strlen(file) >= sizeof(path)) continue;
        strcpy(path, dirs[i]); strcat(path, file);
        execve(path, argv, environ);
        if (errno != ENOENT) saved = errno;
    }
    errno = saved;
    return -1;
}
pid_t waitpid(pid_t pid, int *st, int opt) { return (pid_t)__ret(__syscall6(SYS_wait4, pid, (long)st, opt, 0, 0, 0)); }
pid_t wait(int *st) { return waitpid(-1, st, 0); }
int kill(int pid, int sig) { return (int)__ret(__sc2(SYS_kill, pid, sig)); }

int nanosleep(const struct timespec *rq, struct timespec *rem) {
    if (rem) { rem->tv_sec = 0; rem->tv_nsec = 0; }
    return (int)__ret(__sc2(SYS_nanosleep, rq, 0));
}
unsigned int sleep(unsigned int s) { struct timespec t = { s, 0 }; nanosleep(&t, NULL); return 0; }
int usleep(unsigned long us) { struct timespec t = { (time_t)(us / 1000000), (long)(us % 1000000) * 1000 }; return nanosleep(&t, NULL); }

int brk(void *a) { long r = __sc1(SYS_brk, a); if ((void *)r != a && a) { errno = ENOMEM; return -1; } return 0; }
void *sbrk(long inc) {
    long cur = __sc1(SYS_brk, 0);
    if (inc == 0) return (void *)cur;
    long want = cur + inc;
    if (__sc1(SYS_brk, want) != want) { errno = ENOMEM; return (void *)-1; }
    return (void *)cur;
}
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    long r = __syscall6(SYS_mmap, (long)addr, (long)len, prot, flags, fd, off);
    if ((unsigned long)r > (unsigned long)-4096L) { errno = (int)-r; return MAP_FAILED; }
    return (void *)r;
}
int munmap(void *a, size_t n) { return (int)__ret(__sc2(SYS_munmap, a, n)); }

long sysconf(int name) {
    switch (name) { case _SC_PAGESIZE: return 4096; case _SC_CLK_TCK: return 100; case _SC_OPEN_MAX: return 16; }
    errno = EINVAL;
    return -1;
}
int uname(struct utsname *u) { return (int)__ret(__sc1(SYS_uname, u)); }
ssize_t getrandom(void *b, size_t n, unsigned fl) { return __ret(__sc3(SYS_getrandom, b, n, fl)); }
int gettimeofday(struct timeval *tv, struct timezone *tz) { (void)tz; return (int)__ret(__sc2(SYS_gettimeofday, tv, 0)); }
int clock_gettime(clockid_t c, struct timespec *ts) { return (int)__ret(__sc2(SYS_clock_gettime, c, ts)); }
int clock_getres(clockid_t c, struct timespec *ts) { return (int)__ret(__sc2(SYS_clock_getres, c, ts)); }

int tcgetattr(int fd, struct termios *t) { return (int)__ret(__sc3(SYS_ioctl, fd, 0x5401, t)); }
int tcsetattr(int fd, int act, const struct termios *t) { return (int)__ret(__sc3(SYS_ioctl, fd, 0x5402 + act, t)); }
void cfmakeraw(struct termios *t) {
    t->c_iflag &= ~(unsigned)(IXON | ICRNL);
    t->c_oflag &= ~(unsigned)OPOST;
    t->c_lflag &= ~(unsigned)(ECHO | ICANON | ISIG);
    t->c_cc[VMIN] = 1; t->c_cc[VTIME] = 0;
}

/* ---- directories ---- */
struct __DIR { int fd; int pos, len; char buf[1024]; struct dirent ent; };
struct linux_dirent64 { uint64_t ino; int64_t off; unsigned short reclen; unsigned char type; char name[]; };

DIR *opendir(const char *path) {
    int fd = open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return NULL;
    DIR *d = calloc(1, sizeof(*d));
    if (!d) { close(fd); errno = ENOMEM; return NULL; }
    d->fd = fd;
    return d;
}
struct dirent *readdir(DIR *d) {
    if (d->pos >= d->len) {
        long r = __sc3(SYS_getdents64, d->fd, d->buf, sizeof(d->buf));
        if (r <= 0) { if (r < 0) errno = (int)-r; return NULL; }
        d->pos = 0; d->len = (int)r;
    }
    struct linux_dirent64 *e = (struct linux_dirent64 *)(d->buf + d->pos);
    d->pos += e->reclen;
    d->ent.d_ino = e->ino; d->ent.d_off = e->off; d->ent.d_reclen = e->reclen; d->ent.d_type = e->type;
    strncpy(d->ent.d_name, e->name, sizeof(d->ent.d_name) - 1);
    d->ent.d_name[sizeof(d->ent.d_name) - 1] = 0;
    return &d->ent;
}
int closedir(DIR *d) { int r = close(d->fd); free(d); return r; }
void rewinddir(DIR *d) { lseek(d->fd, 0, SEEK_SET); d->pos = d->len = 0; }
