/* BrackOS extensions: things that have no POSIX equivalent. See docs/OS_API.md. */
#ifndef _BRACK_H
#define _BRACK_H
#include <stdint.h>
#include <stddef.h>

/* ---- Input events (syscall 501) ---- */
#define BRACK_EV_NONE         0
#define BRACK_EV_KEY          1
#define BRACK_EV_MOUSE_MOVE   2
#define BRACK_EV_MOUSE_BUTTON 3
#define BRACK_BTN_LEFT   0x01
#define BRACK_BTN_RIGHT  0x02
#define BRACK_BTN_MIDDLE 0x04
/* Special keys arrive as single control-character codes in .key */
#define BRACK_KEY_UP     0x11
#define BRACK_KEY_DOWN   0x12
#define BRACK_KEY_LEFT   0x13
#define BRACK_KEY_RIGHT  0x14
#define BRACK_KEY_HOME   0x1C
#define BRACK_KEY_END    0x1D
#define BRACK_KEY_DELETE 0x1E

typedef struct { int32_t type, key, buttons, changed, x, y, dx, dy; } brack_event_t;

/* 1 = event stored in *ev, 0 = none (timeout), <0 = -errno. timeout_ms: 0 = poll, <0 = wait forever. */
int brack_input_poll(brack_event_t *ev, int timeout_ms);

/* Read one key without echo, waiting up to timeout_ms (<0 forever). Returns the key, 0 on timeout, -1 on error.
 * Mouse events are skipped. */
int brack_getkey(int timeout_ms);

/* Download http:// or https:// into buf. Returns the body size, or a negative BRACK_FETCH_* value / -errno. */
#define BRACK_FETCH_BAD_URL   (-101)
#define BRACK_FETCH_TLS       (-102)
#define BRACK_FETCH_DNS       (-103)
#define BRACK_FETCH_CONNECT   (-104)
#define BRACK_FETCH_IO        (-105)
#define BRACK_FETCH_RESPONSE  (-106)
#define BRACK_FETCH_STOPPED   (-107)
#define BRACK_FETCH_REDIRECTS (-108)
#define BRACK_FETCH_TOO_BIG   (-27)
long brack_fetch(const char *url, void *buf, size_t cap, int *http_status);

#endif
