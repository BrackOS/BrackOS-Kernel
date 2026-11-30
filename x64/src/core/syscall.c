#include "syscall.h"
#include "sched.h"
#include "process.h"
#include "vmm.h"
#include "http.h"
#include "tls.h"
#include "vga.h"
#include "pmm.h"
#include "heap.h"
#include "string.h"
#include "input.h"
#include "timer.h"
#include "io.h"
#include "gdt.h"
#include "vfs.h"
#include "clock.h"
#include "gui_app.h"
#include "entropy.h"
#include "version.h"

/* Linux x86-64 system call numbers (the subset we implement) */
#define SYS_read         0
#define SYS_write        1
#define SYS_open         2
#define SYS_close        3
#define SYS_stat         4
#define SYS_fstat        5
#define SYS_lstat        6
#define SYS_lseek        8
#define SYS_ftruncate    77
#define SYS_getcwd       79
#define SYS_chdir        80
#define SYS_rename       82
#define SYS_mkdir        83
#define SYS_rmdir        84
#define SYS_unlink       87
#define SYS_readlink     89
#define SYS_getdents64   217
#define SYS_mmap         9
#define SYS_munmap       11
#define SYS_brk          12
#define SYS_sched_yield  24
#define SYS_nanosleep    35
#define SYS_getpid       39
#define SYS_fork         57
#define SYS_execve       59
#define SYS_exit         60
#define SYS_wait4        61
#define SYS_getppid      110
#define SYS_exit_group   231

/* Added with the application API (see docs/OS_API.md) */
#define SYS_rt_sigaction   13
#define SYS_rt_sigprocmask 14
#define SYS_ioctl          16
#define SYS_readv          19
#define SYS_writev         20
#define SYS_mprotect       10
#define SYS_madvise        28
#define SYS_uname          63
#define SYS_kill           62
#define SYS_fcntl          72
#define SYS_fsync          74
#define SYS_umask          95
#define SYS_gettimeofday   96
#define SYS_getuid         102
#define SYS_getgid         104
#define SYS_geteuid        107
#define SYS_getegid        108
#define SYS_time           201
#define SYS_clock_gettime  228
#define SYS_clock_getres   229
#define SYS_getrandom      318

#define ENOENT   2
#define ENOMEM  12
#define EFAULT  14
#define EINVAL  22
#define ENOSYS  38
#define ENAMETOOLONG 36
#define ESRCH    3
#define EBADF    9
#define ENOTTY  25

#define MSR_EFER   0xC0000080
#define MSR_STAR   0xC0000081
#define MSR_LSTAR  0xC0000082
#define MSR_SFMASK 0xC0000084

uint64_t user_rsp_scratch = 0;           /* used by syscall_entry while switching stacks */

void syscall_entry(void);

/* The SYSCALL instruction does not switch stacks or save anything, so this
 * stub does it by hand and builds the same trap frame the interrupt stubs do. */
__asm__(
    ".intel_syntax noprefix\n"
    ".text\n"
    ".global syscall_entry\n"
    "syscall_entry:\n"
    "    mov [rip + user_rsp_scratch], rsp\n"
    "    mov rsp, [rip + kernel_rsp_scratch]\n"
    "    push 0x1B\n"                                   /* ss  (user data selector) */
    "    push qword ptr [rip + user_rsp_scratch]\n"     /* user rsp */
    "    push r11\n"                                    /* rflags (saved by SYSCALL) */
    "    push 0x23\n"                                   /* cs  (user code selector) */
    "    push rcx\n"                                    /* rip (saved by SYSCALL) */
    "    push 0\n"                                      /* error code */
    "    push 0x80\n"                                   /* vector: marks a syscall */
    "    push rax\n"
    "    push rbx\n"
    "    push rcx\n"
    "    push rdx\n"
    "    push rsi\n"
    "    push rdi\n"
    "    push rbp\n"
    "    push r8\n"
    "    push r9\n"
    "    push r10\n"
    "    push r11\n"
    "    push r12\n"
    "    push r13\n"
    "    push r14\n"
    "    push r15\n"
    "    mov rdi, rsp\n"
    "    cld\n"
    "    call syscall_dispatch\n"
    "    cli\n"
    "    pop r15\n"
    "    pop r14\n"
    "    pop r13\n"
    "    pop r12\n"
    "    pop r11\n"
    "    pop r10\n"
    "    pop r9\n"
    "    pop r8\n"
    "    pop rbp\n"
    "    pop rdi\n"
    "    pop rsi\n"
    "    pop rdx\n"
    "    pop rcx\n"
    "    pop rbx\n"
    "    pop rax\n"
    "    add rsp, 16\n"
    "    iretq\n"
    ".att_syntax prefix\n"
);

void syscall_init(void) {
    write_msr(MSR_EFER, read_msr64(MSR_EFER) | 1);                    /* SCE: enable SYSCALL */
    write_msr(MSR_STAR, ((uint64_t)0x10 << 48) | ((uint64_t)SEL_KERNEL_CODE << 32));
    write_msr(MSR_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
    write_msr(MSR_SFMASK, 0x700);                                     /* clear IF, DF, TF on entry */
}

/* ---- Individual system calls ---- */

static long sys_write(long fd, uint64_t ubuf, uint64_t count) {
    if (vfs_is_file_fd((int)fd)) return vfs_write((int)fd, ubuf, count);
    if (fd != 1 && fd != 2) return -9;                       /* EBADF */
    char buf[256];
    uint64_t done = 0;
    while (done < count) {
        size_t chunk = (count - done > sizeof(buf)) ? sizeof(buf) : (size_t)(count - done);
        if (copy_from_user(buf, ubuf + done, chunk) != 0) return done ? (long)done : -EFAULT;
        for (size_t i = 0; i < chunk; i++) vga_putchar(buf[i]);
        done += chunk;
    }
    return (long)done;
}

/* Console input. Cooked mode (the default) returns one edited line at a time; raw mode
 * (ICANON cleared with ioctl TCSETS) hands over keys as they arrive, following VMIN/VTIME. */
#define TTY_ISIG   0x0001
#define TTY_ICANON 0x0002
#define TTY_ECHO   0x0008

static void tty_echo(char c) {
    if (c == '\n' || c == '\t' || ((unsigned char)c >= 32 && (unsigned char)c < 127)) vga_putchar(c);
}

static long sys_read_raw(task_t *t, uint64_t ubuf, uint64_t count) {
    char buf[64];
    size_t max = count < sizeof(buf) ? (size_t)count : sizeof(buf);
    size_t need = t->tty_vmin < max ? t->tty_vmin : max;            /* bytes to wait for */
    uint64_t deadline = (t->tty_vmin == 0 && t->tty_vtime) ? timer_get_ticks() + (uint64_t)t->tty_vtime * 10 : 0;
    size_t n = 0;
    for (;;) {
        input_event_t ev;
        while (n < max && input_poll(&ev)) {
            if (ev.type != INPUT_KEY) continue;
            buf[n++] = ev.key;
            if (t->tty_lflag & TTY_ECHO) tty_echo(ev.key);
        }
        if (n > 0 && n >= need) break;
        if (need == 0 && (!deadline || timer_get_ticks() >= deadline)) break;   /* poll, or timed out */
        sched_sleep_ticks(1);
    }
    if (n && copy_to_user(ubuf, buf, n) != 0) return -EFAULT;
    return (long)n;
}

static long sys_read(long fd, uint64_t ubuf, uint64_t count) {
    if (vfs_is_file_fd((int)fd)) return vfs_read((int)fd, ubuf, count);
    if (fd != 0) return -EBADF;
    if (count == 0) return 0;
    task_t *t = sched_current();
    if (!(t->tty_lflag & TTY_ICANON)) return sys_read_raw(t, ubuf, count);
    char line[256];
    size_t max = count < sizeof(line) ? (size_t)count : sizeof(line);
    size_t n = 0;
    int echo = (t->tty_lflag & TTY_ECHO) != 0;

    for (;;) {
        input_event_t ev;
        if (!input_poll(&ev)) { sched_sleep_ticks(1); continue; }   /* let others run meanwhile */
        if (ev.type != INPUT_KEY) continue;
        char c = ev.key;
        if ((unsigned char)c == 4) {                         /* Ctrl-D: end of input */
            if (n == 0) return 0;
            break;
        }
        if (c == '\b') { if (n > 0) { n--; if (echo) vga_backspace(); } continue; }
        if (c == '\n') { line[n++] = '\n'; if (echo) vga_putchar('\n'); break; }
        if ((unsigned char)c >= 32 && (unsigned char)c < 127) {
            line[n++] = c;
            if (echo) vga_putchar(c);
        }
        if (n >= max) break;
    }
    if (copy_to_user(ubuf, line, n) != 0) return -EFAULT;
    return (long)n;
}

static long sys_nanosleep(uint64_t ureq) {
    uint64_t ts[2];
    if (copy_from_user(ts, ureq, sizeof(ts)) != 0) return -EFAULT;
    uint64_t ticks = ts[0] * 100 + (ts[1] + 9999999) / 10000000;   /* 10 ms per tick, rounded up */
    sched_sleep_ticks(ticks);
    return 0;
}

#define PAGE_UP(x) (((x) + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1))
#define BRK_LIMIT  (256ULL << 20)

static long sys_brk(uint64_t addr) {
    task_t *t = sched_current();
    if (addr == 0 || addr < t->brk_start || addr > t->brk_start + BRK_LIMIT) return (long)t->brk;

    uint64_t old_end = PAGE_UP(t->brk), new_end = PAGE_UP(addr);
    if (new_end > old_end) {
        for (uint64_t p = old_end; p < new_end; p += PAGE_SIZE) {
            if (vmm_alloc_page(t->as, p, VM_WRITE) != 0) {          /* undo and report failure */
                for (uint64_t q = old_end; q < p; q += PAGE_SIZE) vmm_unmap_page(t->as, q, 1);
                return (long)t->brk;
            }
        }
    } else {
        for (uint64_t p = new_end; p < old_end; p += PAGE_SIZE) vmm_unmap_page(t->as, p, 1);
    }
    t->brk = addr;
    return (long)addr;
}

#define MAP_ANONYMOUS 0x20
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4

static long sys_mmap(uint64_t len, int prot, int flags, long fd) {
    task_t *t = sched_current();
    if (len == 0 || !(flags & MAP_ANONYMOUS) || fd != -1) return -EINVAL;   /* files: Phase 2 */
    if (len > (1ULL << 46)) return -ENOMEM;                  /* also keeps PAGE_UP from wrapping */
    uint64_t size = PAGE_UP(len);
    if (size > t->mmap_next || t->mmap_next - size < PAGE_UP(t->brk) + (1ULL << 20)) return -ENOMEM;

    uint64_t base = t->mmap_next - size;
    int vf = ((prot & PROT_WRITE) ? VM_WRITE : 0) | ((prot & PROT_EXEC) ? VM_EXEC : 0);
    for (uint64_t p = base; p < base + size; p += PAGE_SIZE) {
        if (vmm_alloc_page(t->as, p, vf) != 0) {
            for (uint64_t q = base; q < p; q += PAGE_SIZE) vmm_unmap_page(t->as, q, 1);
            return -ENOMEM;
        }
    }
    t->mmap_next = base;
    return (long)base;
}

static long sys_munmap(uint64_t addr, uint64_t len) {
    task_t *t = sched_current();
    if ((addr & (PAGE_SIZE - 1)) || len == 0) return -EINVAL;
    if (addr < USER_BASE || addr >= USER_TOP || len > USER_TOP - addr) return -EINVAL;
    uint64_t end = addr + PAGE_UP(len);
    if (end > USER_TOP) end = USER_TOP;
    for (uint64_t p = addr; p < end; p += PAGE_SIZE) vmm_unmap_page(t->as, p, 1);
    return 0;
}

/* Copy a NULL-terminated array of string pointers from user space */
#define EXEC_MAX 16
#define EXEC_STR 128
static int copy_string_array(uint64_t uarr, char (*store)[EXEC_STR], char **out) {
    int n = 0;
    if (uarr == 0) return 0;
    for (;;) {
        uint64_t p;
        if (copy_from_user(&p, uarr + (uint64_t)n * 8, 8) != 0) return -EFAULT;
        if (p == 0) return n;
        if (n >= EXEC_MAX) return -7;                    /* E2BIG */
        int sl = strncpy_from_user(store[n], p, EXEC_STR);
        if (sl == -2) return -7;                         /* E2BIG: argument too long */
        if (sl < 0) return -EFAULT;
        out[n] = store[n];
        n++;
    }
}

static long sys_execve(trap_frame_t *f, uint64_t upath, uint64_t uargv, uint64_t uenvp) {
    char path[EXEC_STR];
    int pl = strncpy_from_user(path, upath, sizeof(path));
    if (pl == -2) return -ENAMETOOLONG;
    if (pl < 0) return -EFAULT;

    char (*args)[EXEC_STR] = (char (*)[EXEC_STR])kmalloc(2 * EXEC_MAX * EXEC_STR);
    if (!args) return -ENOMEM;
    char *argp[EXEC_MAX], *envp[EXEC_MAX];
    int argc = copy_string_array(uargv, args, argp);
    int envc = argc < 0 ? argc : copy_string_array(uenvp, args + EXEC_MAX, envp);
    long r;
    if (argc < 0 || envc < 0) r = (argc < 0) ? argc : envc;
    else {
        if (argc == 0) { strncpy_safe(args[0], path, EXEC_STR); argp[0] = args[0]; argc = 1; }
        r = proc_exec(f, path, argc, argp, envc, envp);
    }
    kfree(args);
    return r;
}

/* ---- Time ---- */

static long put_timespec(uint64_t uts, uint64_t ns) {
    uint64_t v[2] = { ns / 1000000000ULL, ns % 1000000000ULL };
    return copy_to_user(uts, v, sizeof(v)) == 0 ? 0 : -EFAULT;
}

static long sys_clock_gettime(long clk, uint64_t uts) {
    uint64_t ns;
    switch (clk) {
        case 0: case 5:               ns = clock_realtime_ns(); break;                    /* REALTIME(_COARSE) */
        case 1: case 4: case 6: case 7: ns = clock_monotonic_ns(); break;                 /* MONOTONIC*, BOOTTIME */
        case 2: case 3:               ns = sched_current()->cpu_ticks * 10000000ULL; break;  /* CPU time of this process */
        default: return -EINVAL;
    }
    return put_timespec(uts, ns);
}

static long sys_clock_getres(long clk, uint64_t uts) {
    if (clk < 0 || clk > 7) return -EINVAL;
    return uts ? put_timespec(uts, 10000000ULL) : 0;      /* 10 ms */
}

static long sys_gettimeofday(uint64_t utv) {
    if (!utv) return 0;
    uint64_t ns = clock_realtime_ns();
    uint64_t v[2] = { ns / 1000000000ULL, (ns % 1000000000ULL) / 1000 };
    return copy_to_user(utv, v, sizeof(v)) == 0 ? 0 : -EFAULT;
}

static long sys_time(uint64_t utp) {
    uint64_t sec = clock_realtime_ns() / 1000000000ULL;
    if (utp && copy_to_user(utp, &sec, sizeof(sec)) != 0) return -EFAULT;
    return (long)sec;
}

/* ---- Identity, system information, randomness ---- */

static long sys_uname(uint64_t ubuf) {
    char u[6][65];
    memset(u, 0, sizeof(u));
    strncpy_safe(u[0], "BrackOS", 65);
    strncpy_safe(u[1], "brackos", 65);
    strncpy_safe(u[2], BRACKOS_VERSION, 65);
    strncpy_safe(u[3], "BrackOS " BRACKOS_VERSION, 65);
    strncpy_safe(u[4], "x86_64", 65);
    return copy_to_user(ubuf, u, sizeof(u)) == 0 ? 0 : -EFAULT;
}

static long sys_getrandom(uint64_t ubuf, uint64_t len, uint64_t flags) {
    (void)flags;
    if (len > (1ULL << 20)) len = 1ULL << 20;
    uint8_t tmp[256];
    uint64_t done = 0;
    while (done < len) {
        size_t n = (len - done > sizeof(tmp)) ? sizeof(tmp) : (size_t)(len - done);
        entropy_fill(tmp, n);
        if (copy_to_user(ubuf + done, tmp, n) != 0) return done ? (long)done : -EFAULT;
        done += n;
    }
    return (long)done;
}

/* ---- Console control (ioctl) ---- */

#define TCGETS      0x5401
#define TCSETS      0x5402
#define TCSETSW     0x5403
#define TCSETSF     0x5404
#define TIOCGWINSZ  0x5413
#define VTIME_IDX   5
#define VMIN_IDX    6

typedef struct { uint32_t iflag, oflag, cflag, lflag; uint8_t line; uint8_t cc[19]; } k_termios_t;

static long sys_ioctl(long fd, uint64_t req, uint64_t arg) {
    if (fd < 0 || fd > 2) return vfs_is_file_fd((int)fd) ? -ENOTTY : -EBADF;
    task_t *t = sched_current();
    switch (req) {
        case TCGETS: {
            k_termios_t k;
            memset(&k, 0, sizeof(k));
            k.iflag = 0x0100;                         /* ICRNL */
            k.oflag = 0x0005;                         /* OPOST | ONLCR */
            k.cflag = 0x00BF;                         /* B38400 | CS8 | CREAD */
            k.lflag = t->tty_lflag;
            k.cc[0] = 3; k.cc[2] = '\b'; k.cc[4] = 4;                 /* INTR, ERASE, EOF */
            k.cc[VTIME_IDX] = t->tty_vtime;
            k.cc[VMIN_IDX] = t->tty_vmin;
            return copy_to_user(arg, &k, sizeof(k)) == 0 ? 0 : -EFAULT;
        }
        case TCSETS: case TCSETSW: case TCSETSF: {
            k_termios_t k;
            if (copy_from_user(&k, arg, sizeof(k)) != 0) return -EFAULT;
            t->tty_lflag = k.lflag & (TTY_ISIG | TTY_ICANON | TTY_ECHO);
            t->tty_vmin = k.cc[VMIN_IDX];
            t->tty_vtime = k.cc[VTIME_IDX];
            return 0;
        }
        case TIOCGWINSZ: {
            uint16_t ws[4] = { 25, 80, 0, 0 };                      /* rows, cols (approximate) */
            return copy_to_user(arg, ws, sizeof(ws)) == 0 ? 0 : -EFAULT;
        }
        default: return -ENOTTY;
    }
}

#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4

static long sys_fcntl(long fd, long cmd, uint64_t arg) {
    (void)arg;
    if (fd < 0 || fd >= TASK_MAX_FDS) return -EBADF;
    if (fd < 3) { if (cmd == F_GETFD || cmd == F_SETFD || cmd == F_SETFL) return 0; if (cmd == F_GETFL) return 2; return -EINVAL; }
    task_file_t *f = &sched_current()->files[fd];
    if (!f->used) return -EBADF;
    switch (cmd) {
        case F_GETFD: case F_SETFD: case F_SETFL: return 0;
        case F_GETFL: return (long)(f->flags & ~0x80000000u);
        default: return -EINVAL;                              /* F_DUPFD and friends: not supported */
    }
}

/* ---- Vectored I/O ---- */

#define IOV_MAX 64
static long sys_iov(long fd, uint64_t uiov, uint64_t cnt, int writing) {
    if (cnt > IOV_MAX) return -EINVAL;
    long total = 0;
    for (uint64_t i = 0; i < cnt; i++) {
        uint64_t v[2];
        if (copy_from_user(v, uiov + i * 16, 16) != 0) return total ? total : -EFAULT;
        if (v[1] == 0) continue;
        long r = writing ? sys_write(fd, v[0], v[1]) : sys_read(fd, v[0], v[1]);
        if (r < 0) return total ? total : r;
        total += r;
        if ((uint64_t)r < v[1]) break;                        /* short transfer */
    }
    return total;
}

static long sys_kill(long pid, long sig) {
    if (pid <= 0 || sig < 0 || sig > 64) return -EINVAL;
    if (sig == 0) return task_by_pid((int)pid) ? 0 : -ESRCH;   /* existence check */
    return sched_kill((int)pid) == 0 ? 0 : -ESRCH;             /* every signal terminates; kernel threads are immune */
}

/* ---- BrackOS extensions ---- */

/* input_poll(event*, timeout_ms): next key/mouse event; 1 = event stored, 0 = none (timeout),
 * timeout 0 never waits, negative waits forever. */
#define SYS_input_poll 501

typedef struct { int32_t type, key, buttons, changed, x, y, dx, dy; } brack_event_t;

static long sys_input_poll(uint64_t uev, long timeout_ms) {
    uint64_t deadline = timeout_ms > 0 ? timer_get_ticks() + (uint64_t)(timeout_ms + 9) / 10 : 0;
    for (;;) {
        input_event_t ev;
        if (input_poll(&ev)) {
            brack_event_t o = { (int32_t)ev.type, (int32_t)(unsigned char)ev.key, ev.buttons, ev.changed,
                                ev.x, ev.y, ev.dx, ev.dy };
            return copy_to_user(uev, &o, sizeof(o)) == 0 ? 1 : -EFAULT;
        }
        if (timeout_ms == 0) return 0;
        if (timeout_ms > 0 && timer_get_ticks() >= deadline) return 0;
        sched_sleep_ticks(1);
    }
}

/* ---- Windows for programs (see docs/OS_API.md, "Graphical applications") ---- */

#define SYS_gui_create     510
#define SYS_gui_close      511
#define SYS_gui_present    512
#define SYS_gui_event      513
#define SYS_gui_set_title  514
#define SYS_gui_info       515

static long sys_gui_create(long w, long h, long flags, uint64_t utitle) {
    char title[GUI_TITLE_MAX];
    title[0] = 0;
    if (utitle && strncpy_from_user(title, utitle, sizeof(title)) < 0) return -EFAULT;
    return gui_app_create(sched_current()->pid, (int)w, (int)h, (int)flags, title);
}

static long sys_gui_close(long handle) { return gui_app_close(sched_current()->pid, handle); }

/* present(handle, pixels, rect*, stride_bytes): copy a region of the program's picture into its window */
static long sys_gui_present(long handle, uint64_t pixels, uint64_t urect, long stride) {
    gui_rect_t r, *rp = 0;
    if (urect) {
        if (copy_from_user(&r, urect, sizeof(r)) != 0) return -EFAULT;
        rp = &r;
    }
    return gui_app_present(sched_current()->pid, handle, pixels, stride, rp);
}

/* event(handle, event*, timeout_ms): 1 = event stored, 0 = none (timeout 0 polls, negative waits forever) */
static long sys_gui_event(long handle, uint64_t uev, long timeout_ms) {
    int pid = sched_current()->pid;
    uint64_t deadline = timeout_ms > 0 ? timer_get_ticks() + (uint64_t)(timeout_ms + 9) / 10 : 0;
    for (;;) {
        gui_event_t ev;
        long r = gui_app_poll_event(pid, handle, &ev);
        if (r < 0) return r;
        if (r == 1) return copy_to_user(uev, &ev, sizeof(ev)) == 0 ? 1 : -EFAULT;
        if (timeout_ms == 0) return 0;
        if (timeout_ms > 0 && timer_get_ticks() >= deadline) return 0;
        sched_sleep_ticks(1);
    }
}

static long sys_gui_set_title(long handle, uint64_t utitle) {
    char title[GUI_TITLE_MAX];
    title[0] = 0;
    if (utitle && strncpy_from_user(title, utitle, sizeof(title)) < 0) return -EFAULT;
    return gui_app_set_title(sched_current()->pid, handle, title);
}

static long sys_gui_info(long handle, uint64_t uout) {
    int32_t info[8];
    long r = gui_app_info(sched_current()->pid, handle, info);
    if (r < 0) return r;
    return copy_to_user(uout, info, sizeof(info)) == 0 ? 0 : -EFAULT;
}

/* fetch(url, buf, cap, &status): download a http:// or https:// URL into a user buffer.
 * Returns the number of bytes, or -(100 + HTTP error): -101 bad URL, -102 TLS, -103 DNS, -104 connect,
 * -105 I/O, -106 bad response, -107 stopped, -108 redirects; -27 if the body does not fit in cap. */
#define SYS_fetch 500

typedef struct { uint64_t ubuf, cap, off; int overflow, fault; } fetch_ctx_t;

static int fetch_sink(void *c, const uint8_t *d, size_t n) {
    fetch_ctx_t *x = c;
    if (x->off + n > x->cap) { x->overflow = 1; return 1; }
    if (copy_to_user(x->ubuf + x->off, d, n) != 0) { x->fault = 1; return 1; }
    x->off += n;
    return 0;
}

static long sys_fetch(uint64_t uurl, uint64_t ubuf, uint64_t cap, uint64_t ustatus) {
    char url[400];
    int ul = strncpy_from_user(url, uurl, sizeof(url));
    if (ul == -2) return -ENAMETOOLONG;
    if (ul < 0) return -EFAULT;
    if (cap > (64ULL << 20)) return -EINVAL;
    fetch_ctx_t x = { ubuf, cap, 0, 0, 0 };
    http_info_t info;
    int r = http_get(url, fetch_sink, &x, &info);
    int status = info.status;
    if (ustatus && copy_to_user(ustatus, &status, sizeof(status)) != 0) return -EFAULT;
    if (x.fault) return -EFAULT;
    if (x.overflow) return -27;
    if (r == HTTP_E_TLS) { vga_print("fetch: TLS: "); vga_print(tls_error()); vga_print("\n"); }
    if (r != 0) return -(100 - r);
    return (long)x.off;
}

static long sys_wait4(long pid, uint64_t ustatus, long options) {
    int status = 0;
    int r = task_wait((int)pid, &status, (int)(options & 1));
    if (r > 0 && ustatus && copy_to_user(ustatus, &status, sizeof(status)) != 0) return -EFAULT;
    return r;
}

void syscall_dispatch(trap_frame_t *f) {
    __asm__ volatile("sti");                 /* the entry stub ran with interrupts off */

    long ret;
    switch (f->rax) {
        case SYS_read:        ret = sys_read((long)f->rdi, f->rsi, f->rdx); break;
        case SYS_write:       ret = sys_write((long)f->rdi, f->rsi, f->rdx); break;
        case SYS_open:        ret = vfs_open(f->rdi, (int)f->rsi, (int)f->rdx); break;
        case SYS_close:       ret = vfs_close((int)f->rdi); break;
        case SYS_stat:        ret = vfs_stat(f->rdi, f->rsi, 1); break;
        case SYS_lstat:       ret = vfs_stat(f->rdi, f->rsi, 0); break;
        case SYS_fstat:       ret = vfs_fstat((int)f->rdi, f->rsi); break;
        case SYS_lseek:       ret = vfs_lseek((int)f->rdi, (int64_t)f->rsi, (int)f->rdx); break;
        case SYS_ftruncate:   ret = vfs_ftruncate((int)f->rdi, f->rsi); break;
        case SYS_getdents64:  ret = vfs_getdents64((int)f->rdi, f->rsi, f->rdx); break;
        case SYS_getcwd:      ret = vfs_getcwd(f->rdi, f->rsi); break;
        case SYS_chdir:       ret = vfs_chdir(f->rdi); break;
        case SYS_rename:      ret = vfs_rename(f->rdi, f->rsi); break;
        case SYS_mkdir:       ret = vfs_mkdir(f->rdi, (int)f->rsi); break;
        case SYS_rmdir:       ret = vfs_rmdir(f->rdi); break;
        case SYS_unlink:      ret = vfs_unlink(f->rdi); break;
        case SYS_readlink:    ret = vfs_readlink(f->rdi, f->rsi, f->rdx); break;
        case SYS_mmap:        ret = sys_mmap(f->rsi, (int)f->rdx, (int)f->r10, (long)f->r8); break;
        case SYS_munmap:      ret = sys_munmap(f->rdi, f->rsi); break;
        case SYS_brk:         ret = sys_brk(f->rdi); break;
        case SYS_sched_yield: sched_yield(); ret = 0; break;
        case SYS_nanosleep:   ret = sys_nanosleep(f->rdi); break;
        case SYS_getpid:      ret = sched_current()->pid; break;
        case SYS_getppid:     ret = sched_current()->ppid; break;
        case SYS_fork:        ret = proc_fork(f); break;
        case SYS_execve:      ret = sys_execve(f, f->rdi, f->rsi, f->rdx); break;
        case SYS_wait4:       ret = sys_wait4((long)f->rdi, f->rsi, (long)f->rdx); break;
        case SYS_fetch:       ret = sys_fetch(f->rdi, f->rsi, f->rdx, f->r10); break;
        case SYS_input_poll:  ret = sys_input_poll(f->rdi, (long)f->rsi); break;
        case SYS_gui_create:  ret = sys_gui_create((long)f->rdi, (long)f->rsi, (long)f->rdx, f->r10); break;
        case SYS_gui_close:   ret = sys_gui_close((long)f->rdi); break;
        case SYS_gui_present: ret = sys_gui_present((long)f->rdi, f->rsi, f->rdx, (long)f->r10); break;
        case SYS_gui_event:   ret = sys_gui_event((long)f->rdi, f->rsi, (long)f->rdx); break;
        case SYS_gui_set_title: ret = sys_gui_set_title((long)f->rdi, f->rsi); break;
        case SYS_gui_info:    ret = sys_gui_info((long)f->rdi, f->rsi); break;
        case SYS_clock_gettime: ret = sys_clock_gettime((long)f->rdi, f->rsi); break;
        case SYS_clock_getres:  ret = sys_clock_getres((long)f->rdi, f->rsi); break;
        case SYS_gettimeofday:  ret = sys_gettimeofday(f->rdi); break;
        case SYS_time:        ret = sys_time(f->rdi); break;
        case SYS_uname:       ret = sys_uname(f->rdi); break;
        case SYS_getrandom:   ret = sys_getrandom(f->rdi, f->rsi, f->rdx); break;
        case SYS_ioctl:       ret = sys_ioctl((long)f->rdi, f->rsi, f->rdx); break;
        case SYS_fcntl:       ret = sys_fcntl((long)f->rdi, (long)f->rsi, f->rdx); break;
        case SYS_readv:       ret = sys_iov((long)f->rdi, f->rsi, f->rdx, 0); break;
        case SYS_writev:      ret = sys_iov((long)f->rdi, f->rsi, f->rdx, 1); break;
        case SYS_kill:        ret = sys_kill((long)f->rdi, (long)f->rsi); break;
        case SYS_getuid: case SYS_geteuid: case SYS_getgid: case SYS_getegid: ret = 0; break;
        case SYS_umask:       ret = 022; break;
        case SYS_fsync:       ret = 0; break;
        case SYS_mprotect: case SYS_madvise: ret = 0; break;      /* accepted, no effect */
        case SYS_rt_sigaction: case SYS_rt_sigprocmask: ret = 0; break;   /* accepted; signals are never delivered */
        case SYS_exit:
        case SYS_exit_group:  sched_exit_current((int)((f->rdi & 0xFF) << 8)); /* does not return */
        default:              ret = -ENOSYS; break;
    }
    f->rax = (uint64_t)ret;
}
