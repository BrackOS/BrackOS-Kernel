#ifndef GUI_ABI_H
#define GUI_ABI_H

#include <stdint.h>

/* The binary interface between programs and the desktop's window system: event numbers, key codes and the
 * two structures that cross the system-call boundary. The kernel (gui_app.h) and the C library (brack_gui.h)
 * both include this one file, so they cannot disagree. The numbers never change. */

enum {
    GUI_EV_NONE = 0,
    GUI_EV_KEY = 1,          /* key = the character typed, or one of the special key codes below */
    GUI_EV_MOUSE_MOVE = 2,   /* x, y = pointer position inside the window's drawing area */
    GUI_EV_MOUSE_DOWN = 3,   /* buttons = bit mask of the buttons now down */
    GUI_EV_MOUSE_UP = 4,
    GUI_EV_CLOSE = 5,        /* the user clicked the close button: finish up and exit (the desktop ends the program after 3 seconds) */
    GUI_EV_FOCUS = 6         /* extra = 1 the window got the focus, 0 it lost it */
};

#define GUI_BTN_LEFT   0x01
#define GUI_BTN_RIGHT  0x02
#define GUI_BTN_MIDDLE 0x04

#define GUI_KEY_UP        0x11
#define GUI_KEY_DOWN      0x12
#define GUI_KEY_LEFT      0x13
#define GUI_KEY_RIGHT     0x14
#define GUI_KEY_HOME      0x1C
#define GUI_KEY_END       0x1D
#define GUI_KEY_DELETE    0x1E
#define GUI_KEY_ESC       27
#define GUI_KEY_ENTER     '\n'
#define GUI_KEY_BACKSPACE '\b'

typedef struct { int32_t type, key, x, y, buttons, extra; } gui_event_t;     /* 24 bytes */
typedef struct { int32_t x, y, w, h; } gui_rect_t;                           /* 16 bytes */

_Static_assert(sizeof(gui_event_t) == 24 && sizeof(gui_rect_t) == 16, "the window ABI structures changed size");

#endif
