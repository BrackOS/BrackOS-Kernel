/* signals (accepted, never delivered), locale, assert, and the BrackOS extensions */
#include "internal.h"
#include <signal.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <brack.h>

static sighandler_t handlers[65];

sighandler_t signal(int sig, sighandler_t h) {
    if (sig <= 0 || sig > 64 || sig == SIGKILL) { errno = EINVAL; return SIG_ERR; }
    sighandler_t old = handlers[sig];
    handlers[sig] = h;
    return old;
}
/* There is no asynchronous delivery. raise() runs a handler directly, or ends the process. */
int raise(int sig) {
    if (sig <= 0 || sig > 64) { errno = EINVAL; return -1; }
    sighandler_t h = handlers[sig];
    if (h == SIG_IGN) return 0;
    if (h != SIG_DFL) { handlers[sig] = SIG_DFL; h(sig); return 0; }
    if (sig == SIGCHLD) return 0;
    fflush(NULL);
    return kill(getpid(), SIGKILL);
}

char *setlocale(int cat, const char *loc) {
    (void)cat;
    if (!loc || !*loc || !strcmp(loc, "C") || !strcmp(loc, "POSIX")) return (char *)"C";
    return NULL;                                           /* only the C locale exists */
}
struct lconv *localeconv(void) {
    static struct lconv lc = { (char *)".", (char *)"", (char *)"" };
    return &lc;
}

void __assert_fail(const char *expr, const char *file, int line, const char *func) {
    fflush(NULL);
    fprintf(stderr, "%s:%d: %s: Assertion `%s' failed.\n", file, line, func, expr);
    abort();
}

/* ---- BrackOS extensions ---- */
int brack_input_poll(brack_event_t *ev, int timeout_ms) {
    long r = __sc2(SYS_input_poll, ev, timeout_ms);
    if (r < 0) { errno = (int)-r; return -1; }
    return (int)r;
}
int brack_getkey(int timeout_ms) {
    brack_event_t ev;
    for (;;) {
        int r = brack_input_poll(&ev, timeout_ms);
        if (r < 0) return -1;
        if (r == 0) return 0;
        if (ev.type == BRACK_EV_KEY) return ev.key;
    }
}
long brack_fetch(const char *url, void *buf, size_t cap, int *status) {
    int st = 0;
    long r = __syscall6(SYS_fetch, (long)url, (long)buf, (long)cap, (long)&st, 0, 0);
    if (status) *status = st;
    return r;
}
