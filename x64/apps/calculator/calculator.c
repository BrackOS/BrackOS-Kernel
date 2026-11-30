/* Calculator: a window with a display and buttons. Click the buttons or type on the keyboard:
 * digits, + - * /, Enter or = for the result, Backspace, C or Esc to clear. */
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <brack_gui.h>
#include "calc_view.h"

int main(void) {
    int win = gui_window_create(CALC_W, CALC_H, "Calculator");
    if (win < 0) { perror("calculator: cannot open a window (is the desktop running? type gui)"); return errno ? errno : 1; }   /* the desktop turns this into a message */

    canvas_t cv;
    if (canvas_init(&cv, CALC_W, CALC_H) != 0) return 1;
    calc_t calc;
    calc_init(&calc);
    int pressed = -1;

    calc_draw(&cv, &calc, pressed);
    gui_window_present(win, cv.pixels, cv.width, 0);

    for (;;) {
        gui_event_t ev;
        int r = gui_window_next_event(win, &ev, -1);
        if (r < 0) break;                                         /* the window is gone */
        if (r == 0) continue;
        int redraw = 0;
        switch (ev.type) {
        case GUI_EV_CLOSE:
            gui_window_close(win);
            canvas_free(&cv);
            return 0;
        case GUI_EV_KEY: {
            int key = calc_key_from_char(ev.key);
            if (key) { calc_press(&calc, key); redraw = 1; }
            break;
        }
        case GUI_EV_MOUSE_DOWN:
            if (ev.buttons & GUI_BTN_LEFT) { pressed = calc_button_at(ev.x, ev.y); redraw = pressed >= 0; }
            break;
        case GUI_EV_MOUSE_UP:
            if (pressed >= 0) {
                if (calc_button_at(ev.x, ev.y) == pressed) calc_press(&calc, calc_buttons[pressed].key);   /* released over the same button */
                pressed = -1;
                redraw = 1;
            }
            break;
        default: break;
        }
        if (redraw) {
            calc_draw(&cv, &calc, pressed);
            gui_window_present(win, cv.pixels, cv.width, 0);
        }
    }
    canvas_free(&cv);
    return 0;
}
