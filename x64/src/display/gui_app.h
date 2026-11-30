#ifndef GUI_APP_H
#define GUI_APP_H

#include <stdint.h>
#include <stddef.h>
#include "gui_abi.h"

/* Windows that belong to programs (see docs/OS_API.md, "Graphical applications").
 *
 * A program asks for a window and gets a handle. The window has a pixel buffer in kernel memory; the
 * program draws in its own memory and copies finished pictures in with present(). The desktop (which
 * runs in the shell's thread and is the only code that ever touches the screen) notices the changes
 * within one timer tick, draws them, and sends keyboard and mouse events back through a queue.
 *
 * This file is the shared object: the system calls use the first half, the desktop the second.
 * Everything that two threads can touch at once is protected by turning interrupts off for a few
 * instructions (the system has one CPU). Pixel copying itself is done outside those sections. */

#define GUI_MAX_APPS   8
#define GUI_QUEUE_LEN  64
#define GUI_TITLE_MAX  40

enum { GUI_SLOT_FREE = 0, GUI_SLOT_NEW, GUI_SLOT_ACTIVE, GUI_SLOT_CLOSING };

typedef struct {
    int state;
    int owner;                          /* pid of the program */
    int gen;                            /* changes every time the slot is reused, so old handles stop working */
    int w, h;                           /* size of the drawing area */
    uint32_t *pixels;                   /* w * h, format 0x00RRGGBB */
    char title[GUI_TITLE_MAX];
    int title_changed;
    int focused;
    int busy;                           /* system calls currently copying into pixels */
    int dirty, dx0, dy0, dx1, dy1;      /* changed region (since the desktop last looked) */
    gui_event_t queue[GUI_QUEUE_LEN];
    int qhead, qtail;
} gui_app_t;

/* ---- used by the system calls (pid = the calling process) ---- */

/* The calls return a non-negative result or a negative errno value. */
long gui_app_create(int pid, int w, int h, int flags, const char *title);
long gui_app_close(int pid, long handle);
long gui_app_present(int pid, long handle, uint64_t user_pixels, long stride_bytes, const gui_rect_t *rect);   /* rect may be NULL */
long gui_app_set_title(int pid, long handle, const char *title);
long gui_app_poll_event(int pid, long handle, gui_event_t *out);          /* 1 = event stored, 0 = none */
long gui_app_info(int pid, long handle, int32_t out[8]);                  /* w, h, focused, screen w, screen h, ... */

/* ---- used by the desktop ---- */

void gui_app_set_available(int on, int screen_w, int screen_h);
int  gui_app_is_available(void);
gui_app_t *gui_app_slot(int slot);
void gui_app_adopt(int slot);                       /* NEW -> ACTIVE (the desktop made a window for it) */
void gui_app_mark_closing(int slot);
int  gui_app_reap(int slot);                        /* frees a CLOSING slot once no system call is using it; 1 if freed */
void gui_app_post(int slot, const gui_event_t *ev); /* never blocks; a full queue drops mouse moves first */
int  gui_app_take_dirty(int slot, gui_rect_t *r);   /* 1 if something changed (and clears it) */
int  gui_app_take_title(int slot, char *out, int cap);
void gui_app_set_focused(int slot, int focused);

#endif
