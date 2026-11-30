/* System call wrappers for windows (kept apart from the drawing code so a test can replace them). */
#include "internal.h"
#include <brack_gui.h>
#include <string.h>

#define SYS_gui_create     510
#define SYS_gui_close      511
#define SYS_gui_present    512
#define SYS_gui_event      513
#define SYS_gui_set_title  514
#define SYS_gui_info       515

int gui_window_create(int width, int height, const char *title) {
    return (int)__ret(__sc4(SYS_gui_create, width, height, 0, title));
}
int gui_window_close(int window) { return (int)__ret(__sc1(SYS_gui_close, window)); }
int gui_window_set_title(int window, const char *title) { return (int)__ret(__sc2(SYS_gui_set_title, window, title)); }
int gui_window_info(int window, gui_info_t *info) { return (int)__ret(__sc2(SYS_gui_info, window, info)); }
int gui_window_present(int window, const uint32_t *pixels, int stride_pixels, const gui_rect_t *region) {
    return (int)__ret(__sc4(SYS_gui_present, window, pixels, region, (long)stride_pixels * 4));
}
int gui_window_next_event(int window, gui_event_t *ev, int timeout_ms) {
    return (int)__ret(__sc3(SYS_gui_event, window, ev, timeout_ms));
}
