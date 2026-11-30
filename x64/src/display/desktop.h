#ifndef DESKTOP_H
#define DESKTOP_H

#include "input.h"

/* The graphical desktop: a blue background, a taskbar with a Start menu, task buttons and a clock,
 * and movable windows. Colours and a few options come from /Settings/OS/desktop.txt
 * (see src/core/settings.h); every setting has a default, so the desktop works without the file.
 *
 * desktop_run() is what the `gui` shell command calls. The rest is split out so the same code can
 * be driven by fake events in a host test (tests/gui_snapshot.c). */

void desktop_run(void);                                /* shows the desktop until the user exits to the shell */

void desktop_init(void);                               /* read the settings and draw everything */
int  desktop_handle_event(const input_event_t *ev);    /* 1 = the user asked to go back to the shell */
void desktop_tick(void);                               /* call often; updates the clock and live windows */
void desktop_redraw_all(void);

/* For tests */
void desktop_shutdown_apps(void);                      /* end every program that has a window (used when the desktop is left) */
int  desktop_task_button_count(void);
void desktop_menu_point(int which, int *x, int *y);   /* 0 About, 1 System Info, 2 Settings, 3 Exit, 10+n pinned app n */
int  desktop_settings_point(int kind, int row, int k, int *x, int *y);   /* centre of a control in the Settings window */
int  desktop_toast_active(void);
const char *desktop_toast_text(void);
int  desktop_window_minimized(int index);
int  desktop_pin_count(void);
void desktop_pin_rect(int index, int *x, int *y, int *w, int *h);
int  desktop_window_count(void);
int  desktop_menu_is_open(void);
int  desktop_focused_kind(void);                       /* -1 if no window has the focus */
void desktop_window_rect(int index, int *x, int *y, int *w, int *h);   /* index in z order, 0 = bottom */

#endif
