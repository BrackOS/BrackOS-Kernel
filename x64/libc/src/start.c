/* Program entry point, process exit, environment, setjmp/longjmp. */
#include "internal.h"
#include <stdlib.h>
#include <setjmp.h>

char **environ;
static void (*atexit_fns[32])(void);
static int atexit_n;

int main(int argc, char **argv, char **envp);

/* The kernel starts us with the stack: argc, argv[], NULL, envp[], NULL, auxv */
__asm__(".text\n.global _start\n_start:\n"
        "    xor %ebp, %ebp\n"
        "    mov %rsp, %rdi\n"
        "    and $-16, %rsp\n"
        "    call __libc_start_main\n"
        "    hlt\n");

__attribute__((used, noreturn)) void __libc_start_main(long *sp) {
    int argc = (int)sp[0];
    char **argv = (char **)(sp + 1);
    environ = argv + argc + 1;
    __stdio_init();
    exit(main(argc, argv, environ));
}

int atexit(void (*fn)(void)) {
    if (atexit_n >= 32) return -1;
    atexit_fns[atexit_n++] = fn;
    return 0;
}

void exit(int code) {
    while (atexit_n > 0) atexit_fns[--atexit_n]();
    __stdio_flush_all();
    _Exit(code);
}

void _Exit(int code) { for (;;) __sc1(SYS_exit_group, code); }
void _exit(int code) { for (;;) __sc1(SYS_exit_group, code); }
void abort(void) {
    __stdio_flush_all();
    __sc2(SYS_kill, __sc0(SYS_getpid), 9);     /* BrackOS ends the process; Linux too (SIGKILL) */
    _Exit(134);
}

/* ---- setjmp / longjmp: callee-saved registers, stack pointer, return address ---- */
__asm__(".text\n"
        ".global setjmp\n.global _setjmp\n"
        "setjmp:\n_setjmp:\n"
        "    mov %rbx, 0(%rdi)\n    mov %rbp, 8(%rdi)\n"
        "    mov %r12, 16(%rdi)\n   mov %r13, 24(%rdi)\n"
        "    mov %r14, 32(%rdi)\n   mov %r15, 40(%rdi)\n"
        "    lea 8(%rsp), %rdx\n    mov %rdx, 48(%rdi)\n"     /* rsp after return */
        "    mov (%rsp), %rdx\n     mov %rdx, 56(%rdi)\n"     /* return address */
        "    xor %eax, %eax\n    ret\n"
        ".global longjmp\n.global _longjmp\n"
        "longjmp:\n_longjmp:\n"
        "    mov %esi, %eax\n    test %eax, %eax\n    jnz 1f\n    inc %eax\n1:\n"
        "    mov 0(%rdi), %rbx\n    mov 8(%rdi), %rbp\n"
        "    mov 16(%rdi), %r12\n   mov 24(%rdi), %r13\n"
        "    mov 32(%rdi), %r14\n   mov 40(%rdi), %r15\n"
        "    mov 48(%rdi), %rsp\n"
        "    jmp *56(%rdi)\n");

/* ---- environment ---- */
static int env_owned;           /* environ was copied to the heap by us */

static size_t env_count(void) { size_t n = 0; if (environ) while (environ[n]) n++; return n; }

char *getenv(const char *name) {
    size_t l = 0;
    while (name[l]) l++;
    if (!l || !environ) return NULL;
    for (char **e = environ; *e; e++) {
        size_t i = 0;
        while (i < l && (*e)[i] == name[i]) i++;
        if (i == l && (*e)[l] == '=') return *e + l + 1;
    }
    return NULL;
}

static int env_grow(size_t extra) {
    size_t n = env_count();
    char **ne = malloc((n + extra + 1) * sizeof(char *));
    if (!ne) return -1;
    for (size_t i = 0; i < n; i++) ne[i] = environ[i];
    ne[n] = NULL;
    if (env_owned) free(environ);
    environ = ne;
    env_owned = 1;
    return 0;
}

int unsetenv(const char *name) {
    size_t l = 0;
    while (name[l]) l++;
    if (!l) { errno = EINVAL; return -1; }
    if (!environ) return 0;
    for (char **e = environ; *e; e++) {
        size_t i = 0;
        while (i < l && (*e)[i] == name[i]) i++;
        if (i == l && (*e)[l] == '=') { for (char **f = e; *f; f++) f[0] = f[1]; return 0; }
    }
    return 0;
}

int putenv(char *s) {
    size_t l = 0;
    while (s[l] && s[l] != '=') l++;
    if (!s[l] || !l) { errno = EINVAL; return -1; }
    char name[256];
    if (l >= sizeof(name)) { errno = EINVAL; return -1; }
    for (size_t i = 0; i < l; i++) name[i] = s[i];
    name[l] = 0;
    unsetenv(name);
    if (env_grow(1) != 0) { errno = ENOMEM; return -1; }
    environ[env_count()] = s;
    environ[env_count() + 1] = NULL;
    return 0;
}

int setenv(const char *name, const char *val, int overwrite) {
    size_t nl = 0, vl = 0;
    while (name[nl]) nl++;
    while (val[vl]) vl++;
    if (!nl) { errno = EINVAL; return -1; }
    for (size_t i = 0; i < nl; i++) if (name[i] == '=') { errno = EINVAL; return -1; }
    if (getenv(name) && !overwrite) return 0;
    char *s = malloc(nl + vl + 2);
    if (!s) { errno = ENOMEM; return -1; }
    for (size_t i = 0; i < nl; i++) s[i] = name[i];
    s[nl] = '=';
    for (size_t i = 0; i <= vl; i++) s[nl + 1 + i] = val[i];
    unsetenv(name);
    if (env_grow(1) != 0) { free(s); errno = ENOMEM; return -1; }
    size_t n = env_count();
    environ[n] = s;
    environ[n + 1] = NULL;
    return 0;
}
