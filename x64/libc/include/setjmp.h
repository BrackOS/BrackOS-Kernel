#ifndef _SETJMP_H
#define _SETJMP_H
typedef long jmp_buf[8];     /* rbx rbp r12 r13 r14 r15 rsp rip */
typedef jmp_buf sigjmp_buf;
int setjmp(jmp_buf env) __attribute__((returns_twice));
void longjmp(jmp_buf env, int val) __attribute__((noreturn));
int _setjmp(jmp_buf env) __attribute__((returns_twice));
void _longjmp(jmp_buf env, int val) __attribute__((noreturn));
#define sigsetjmp(e, s) setjmp(e)
#define siglongjmp(e, v) longjmp(e, v)
#endif
