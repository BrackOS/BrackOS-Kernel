/* Pong: you are the left paddle. Move with the mouse or the Up/Down (or W/S) keys, Space serves and pauses,
 * R starts over, Esc pauses. The game also pauses when the window loses the focus. */
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <time.h>
#include <brack_gui.h>
#include "pong_view.h"

#ifdef APP_HOST_TEST
extern double host_now(void);                              /* the test supplies a fake clock */
#define NOW() host_now()
#else
static double NOW(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
#endif

typedef struct {
    pong_t game;
    double mouse_y;                                         /* pointer position inside the court, or -1 */
    int key_dir;                                            /* -1 up, 0, +1 down: set by key presses, which repeat while held */
} ctx_t;

/* Returns 1 when the program should quit */
static int handle(ctx_t *c, const gui_event_t *ev) {
    switch (ev->type) {
    case GUI_EV_CLOSE:
        return 1;
    case GUI_EV_MOUSE_MOVE:
    case GUI_EV_MOUSE_DOWN:
        c->mouse_y = ev->y;
        c->key_dir = 0;
        if (ev->type == GUI_EV_MOUSE_DOWN) pong_action(&c->game);
        break;
    case GUI_EV_FOCUS:
        if (!ev->extra) { pong_pause(&c->game); c->key_dir = 0; }
        break;
    case GUI_EV_KEY:
        switch (ev->key) {
        case GUI_KEY_UP: case 'w': case 'W': c->key_dir = -1; break;
        case GUI_KEY_DOWN: case 's': case 'S': c->key_dir = 1; break;
        case ' ': pong_action(&c->game); break;
        case GUI_KEY_ESC: pong_pause(&c->game); break;
        case 'r': case 'R': pong_restart(&c->game); break;
        case '1': case '2': case '3': pong_set_level(&c->game, ev->key - '0'); break;
        default: break;
        }
        break;
    default: break;
    }
    return 0;
}

int main(void) {
    int win = gui_window_create(PONG_W, PONG_H, "Pong");
    if (win < 0) { perror("pong: cannot open a window (is the desktop running? type gui)"); return errno ? errno : 1; }   /* the desktop turns this into a message */

    canvas_t cv;
    if (canvas_init(&cv, PONG_W, PONG_H) != 0) return 1;
    ctx_t c;
    pong_new_game(&c.game, (uint32_t)(NOW() * 1000.0));
    c.mouse_y = -1;
    c.key_dir = 0;
    double last = NOW();
    int quit = 0;

    while (!quit) {
        gui_event_t ev;
        int r;
        while (!quit && (r = gui_window_next_event(win, &ev, 0)) > 0) quit = handle(&c, &ev);   /* everything that has arrived */
        if (quit || r < 0) break;                                                               /* r < 0: the window is gone */

        double now = NOW();
        pong_step(&c.game, now - last, c.mouse_y, c.key_dir);
        last = now;
        c.key_dir = 0;

        pong_draw(&cv, &c.game);
        if (gui_window_present(win, cv.pixels, cv.width, 0) < 0) break;

        r = gui_window_next_event(win, &ev, 25);                                                 /* wait, but at most one frame */
        if (r < 0) break;
        if (r > 0) quit = handle(&c, &ev);
    }
    gui_window_close(win);
    canvas_free(&cv);
    return 0;
}
