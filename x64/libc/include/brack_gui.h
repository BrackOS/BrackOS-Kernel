/* Windows and drawing for BrackOS programs. See docs/OS_API.md, "Graphical applications".
 *
 * A program asks the desktop for a window, draws its picture in a canvas (a block of its own memory),
 * and presents the canvas to put the picture in the window. Keyboard and mouse input arrives as events.
 * Windows only exist while the desktop is running (the `gui` command). */
#ifndef _BRACK_GUI_H
#define _BRACK_GUI_H
#include <stdint.h>
#include <stddef.h>

/* ---- events ---- (the numbers, key codes and the two event structures are defined in one shared file) */
#include "../../src/display/gui_abi.h"

typedef struct { int32_t width, height, focused, screen_width, screen_height, reserved[3]; } gui_info_t;

/* ---- windows ----
 * All functions return a value >= 0 on success, or -1 with errno set:
 *   ENODEV  the desktop is not running      EINVAL  bad size      EMFILE  too many windows
 *   EBADF   the window is gone (closed by the user, or the desktop ended): stop and exit */

/* width x height is the drawing area (the desktop adds the title bar); at most the screen size.
 * Returns a window handle. */
int gui_window_create(int width, int height, const char *title);
int gui_window_close(int window);
int gui_window_set_title(int window, const char *title);
int gui_window_info(int window, gui_info_t *info);

/* Put (part of) the canvas in the window. `pixels` is the canvas's first pixel, `stride_pixels` the number
 * of pixels per row; region NULL means everything. Only the region is copied, so small updates are cheap. */
int gui_window_present(int window, const uint32_t *pixels, int stride_pixels, const gui_rect_t *region);

/* Next event for the window. Returns 1 and fills *ev, or 0 if none arrived within timeout_ms
 * (0 = do not wait, negative = wait forever). Waiting with a timeout is also the way to run a game loop. */
int gui_window_next_event(int window, gui_event_t *ev, int timeout_ms);

/* ---- drawing ---- */

typedef struct { uint32_t *pixels; int width, height; } canvas_t;       /* pixels are 0x00RRGGBB */
#define RGB(r, g, b) ((uint32_t)(((r) & 255) << 16 | ((g) & 255) << 8 | ((b) & 255)))

int  canvas_init(canvas_t *c, int width, int height);                    /* 0 or -1; the canvas starts black */
void canvas_free(canvas_t *c);
void canvas_clear(canvas_t *c, uint32_t color);
void canvas_fill_rect(canvas_t *c, int x, int y, int w, int h, uint32_t color);
void canvas_rect(canvas_t *c, int x, int y, int w, int h, uint32_t color);          /* 1 pixel outline */
void canvas_line(canvas_t *c, int x0, int y0, int x1, int y1, uint32_t color);
void canvas_fill_circle(canvas_t *c, int cx, int cy, int radius, uint32_t color);
void canvas_set_pixel(canvas_t *c, int x, int y, uint32_t color);
uint32_t canvas_get_pixel(const canvas_t *c, int x, int y);

/* Text in the built-in 8x8 font, drawn without a background. scale 1 = 8x8 pixels per character, 2 = 16x16... */
void canvas_text(canvas_t *c, int x, int y, const char *text, uint32_t color, int scale);
int  canvas_text_width(const char *text, int scale);
void canvas_text_centered(canvas_t *c, int x, int y, int w, int h, const char *text, uint32_t color, int scale);

#endif
