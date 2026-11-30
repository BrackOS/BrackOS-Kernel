#ifndef PINNED_H
#define PINNED_H

/* Apps pinned to the taskbar.
 *
 *   /Settings/OS/taskbar.txt     pinned_apps=pong,calculator      (names of folders in /apps)
 *   /apps/<name>/app.txt         name=Pong                        (shown to the user)
 *                                exec=/apps/pong/pong             (the program; default /apps/<name>/<name>)
 *                                icon=pong                        (a built-in icon name; default <name>)
 *
 * An app is pinned only if its app.txt exists. Everything is read when the desktop starts. */

#define MAX_PINS 8

typedef struct {
    char id[24];
    char name[32];
    char exec[96];
    char icon[24];
    int  pid;               /* the running process started from the taskbar, or 0 */
    int  exited;            /* 1 once it has finished (until pinned_ack_exit) */
    int  exit_status;       /* its wait status: exit code << 8, or the signal number */
} pin_t;

void pinned_load(void);
int  pinned_count(void);
const pin_t *pinned_get(int index);
int  pinned_launch(int index);      /* starts the program; returns its pid or a negative error */
int  pinned_pid(int index);         /* pid while it runs, else 0 (also cleans up after a finished program) */
void pinned_ack_exit(int index);    /* the desktop has noticed that the program finished */

#endif
