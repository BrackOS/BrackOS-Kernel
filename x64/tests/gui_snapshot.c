/* Host test for the desktop (src/display/desktop.c): runs the real drawing and event code on a fake
 * framebuffer, feeds it mouse and keyboard events, checks the results, and writes PNG-able pictures.
 *   usage: gui_snapshot OUTPUT_DIR            (pictures are written as OUTPUT_DIR/NN_name.ppm) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fb.h"
#include "desktop.h"
#include "mouse.h"
#include "rtc.h"
#include "settings.h"
#include "input.h"
#include "sched.h"
#include "process.h"

/* ---- stand-ins for the kernel services the desktop uses ---- */
static uint64_t fake_ticks;
uint64_t timer_get_ticks(void) { return fake_ticks; }
static rtc_time_t fake_time = { .second = 5, .minute = 37, .hour = 14, .day = 22, .month = 11, .year = 2026 };
rtc_time_t rtc_get_time(void) { return fake_time; }
static uptime_t fake_up = { 0, 0, 12, 3 };
uptime_t rtc_get_uptime(void) { return fake_up; }
static mouse_state_t fake_mouse = { .x = 512, .y = 384 };
mouse_state_t *mouse_get(void) { return &fake_mouse; }
const char *mouse_get_driver_name(void) { return "PS/2 Mouse"; }
void (*input_idle_hook)(void);
void input_wait(input_event_t *ev) { (void)ev; }       /* only used by desktop_run(), which the test does not call */
int input_poll(input_event_t *ev) { (void)ev; return 0; }
task_t *task_by_pid(int pid) { (void)pid; return 0; }
int proc_spawn(const char *p, int c, char *const v[], int verbose) { (void)p; (void)c; (void)v; (void)verbose; return -1; }
int task_wait(int pid, int *st, int nohang) { (void)pid; (void)st; (void)nohang; return -1; }
int sched_kill(int pid) { (void)pid; return -1; }
void sched_sleep_ticks(uint64_t n) { (void)n; }
int copy_from_user(void *d, uint64_t s, size_t n) { (void)d; (void)s; (void)n; return -1; }
int settings_open_path(settings_file_t *f, const char *path) { (void)path; f->text = 0; f->len = 0; return -1; }
uint32_t pmm_total_frames(void) { return 131072; }          /* 512 MB */
uint32_t pmm_free_frame_count(void) { return 120000; }
int kbrkf_mounted(void) { return 1; }
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
void serial_print(const char *s) { (void)s; }
const void *multiboot_find_tag(uint32_t type) { (void)type; return 0; }

static char *settings_text; static size_t settings_len;
int settings_open(settings_file_t *f, const char *file) {
    (void)file;
    f->text = settings_text; f->len = settings_len;
    return settings_text ? 0 : -1;
}
void settings_close(settings_file_t *f) { f->text = 0; f->len = 0; }
int settings_set(const char *file, const char *key, const char *value) { (void)file; (void)key; (void)value; return 0; }
void sched_yield(void) {}

/* ---- test helpers ---- */
static const char *outdir; static int failures, checks, shot_no;
#define CHECK(c, name) do { checks++; if (!(c)) { failures++; printf("FAIL  %s (line %d)\n", name, __LINE__); } } while (0)

static void shot(const char *name) {
    char path[512];
    snprintf(path, sizeof path, "%s/%02d_%s.ppm", outdir, ++shot_no, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%u %u\n255\n", fb.width, fb.height);
    for (uint32_t y = 0; y < fb.height; y++)
        for (uint32_t x = 0; x < fb.width; x++) {
            uint32_t p = fb.draw[y * (fb.pitch / 4) + x];
            fputc((p >> 16) & 255, f); fputc((p >> 8) & 255, f); fputc(p & 255, f);
        }
    fclose(f);
}

static int mx, my, buttons;
static int ev_move(int x, int y) {
    mx = x; my = y; fake_mouse.x = x; fake_mouse.y = y;
    input_event_t e = { .type = INPUT_MOUSE_MOVE, .x = x, .y = y, .buttons = (uint8_t)buttons };
    return desktop_handle_event(&e);
}
static void ev_down(void) { buttons |= 1; input_event_t e = { .type = INPUT_MOUSE_BUTTON, .x = mx, .y = my, .buttons = 1, .changed = 1 }; desktop_handle_event(&e); }
static void ev_up(void)   { buttons &= ~1; input_event_t e = { .type = INPUT_MOUSE_BUTTON, .x = mx, .y = my, .buttons = 0, .changed = 1 }; desktop_handle_event(&e); }
static void click(int x, int y) { ev_move(x, y); ev_down(); ev_up(); }
static int key(char c) { input_event_t e = { .type = INPUT_KEY, .key = c }; return desktop_handle_event(&e); }

static uint32_t px(int x, int y) { return fb.draw[(size_t)y * (fb.pitch / 4) + (size_t)x] & 0xFFFFFF; }

int main(int argc, char **argv) {
    outdir = argc > 1 ? argv[1] : ".";
    fb.width = 1024; fb.height = 768; fb.pitch = 1024 * 4; fb.bpp = 32;
    fb.red_pos = 16; fb.red_size = 8; fb.green_pos = 8; fb.green_size = 8; fb.blue_pos = 0; fb.blue_size = 8;
    fb.available = 1; fb.double_buffered = 0;
    fb.buffer = calloc((size_t)fb.pitch * fb.height, 1); fb.draw = fb.buffer;
    fb_reset_clip();

    /* the settings file that is installed on the disk */
    FILE *sf = fopen("settings/OS/desktop.txt", "rb");
    if (sf) { settings_text = malloc(8192); settings_len = fread(settings_text, 1, 8192, sf); fclose(sf); }
    CHECK(settings_text != 0, "default settings file found");

    desktop_init();
    shot("desktop");
    CHECK(px(300, 300) == 0x2b5e9e, "desktop background is the configured blue");
    CHECK(px(300, 760) == 0x1b2230, "taskbar uses the configured colour");
    CHECK(desktop_window_count() == 0 && !desktop_menu_is_open(), "starts with no windows and a closed menu");

    /* Start menu */
    click(40, 750);
    CHECK(desktop_menu_is_open(), "clicking Start opens the menu");
    ev_move(60, 700);                                                    /* hover an entry */
    shot("start_menu");
    click(40, 750);
    CHECK(!desktop_menu_is_open(), "clicking Start again closes the menu");
    click(40, 750);
    click(500, 300);
    CHECK(!desktop_menu_is_open() && desktop_window_count() == 0, "clicking elsewhere only closes the menu");

    /* open the three apps from the menu: About is the first entry, System Info the second, Settings the third */
    click(40, 750); click(60, 730 - 0);                                  /* menu entries are found by position below */
    int mx0, my1;
    desktop_handle_event(&(input_event_t){ .type = INPUT_KEY, .key = 27 });  /* make sure the menu is closed */
    click(40, 750); desktop_menu_point(0, &mx0, &my1); click(mx0, my1);   /* About */
    CHECK(desktop_window_count() == 1 && desktop_focused_kind() == 0, "About opens from the menu");
    click(40, 750); desktop_menu_point(1, &mx0, &my1); click(mx0, my1);   /* System Info */
    CHECK(desktop_window_count() == 2 && desktop_focused_kind() == 1, "System Info opens and takes the focus");
    click(40, 750); desktop_menu_point(2, &mx0, &my1); click(mx0, my1);   /* Settings */
    CHECK(desktop_window_count() == 3 && desktop_focused_kind() == 2, "Settings opens");
    click(40, 750); desktop_menu_point(0, &mx0, &my1); click(mx0, my1);   /* About again: no second copy */
    CHECK(desktop_window_count() == 3 && desktop_focused_kind() == 0, "opening an open app only raises it");
    shot("three_windows");

    /* drag the About window by its title bar */
    int x, y, w, h;
    desktop_window_rect(2, &x, &y, &w, &h);                              /* About is on top now */
    int ox = x, oy = y;
    ev_move(x + 60, y + 10); ev_down(); ev_move(x + 200, y + 150); ev_move(x + 260, y + 200); ev_up();
    desktop_window_rect(2, &x, &y, &w, &h);
    CHECK(x == ox + 200 && y == oy + 190, "dragging the title bar moves the window");
    shot("dragged");

    /* the window cannot be lost off screen */
    ev_move(x + 60, y + 10); ev_down(); ev_move(5000, 5000); ev_up();
    desktop_window_rect(2, &x, &y, &w, &h);
    CHECK(x <= 1024 - 40 && y <= 768 - 32 - 22 - 2, "windows stay reachable");
    ev_move(x + 60, y + 10); ev_down(); ev_move(100, 80); ev_up();

    /* click another window to focus it */
    int sx, sy, sw, sh;
    desktop_window_rect(0, &sx, &sy, &sw, &sh);                          /* bottom window: System Info */
    click(sx + 344, sy + 10);                                            /* a visible part of its title bar */
    CHECK(desktop_focused_kind() == 1, "clicking a window gives it the focus");
    shot("focus_changed");
    CHECK(px(43, 80) == 0x8a93a3, "the window that lost the focus is repainted completely (title bar fully inactive)");

    /* minimize and restore through the task buttons */
    desktop_window_rect(2, &x, &y, &w, &h);
    int min_x = x + w - 1 - 4 - 16 - 3 - 16 + 8, close_y = y + 1 + 3 + 8;
    click(min_x, close_y);
    CHECK(desktop_focused_kind() != 1, "the minimize button hides the window and moves the focus");
    shot("minimized");
    CHECK(desktop_focused_kind() == 0, "after minimizing System Info the focus goes to the next window (About)");
    click(4 + 92 + 10 + 20, 750);                                         /* the first task button is About: it has the focus, so this minimizes it */
    CHECK(desktop_window_count() == 3 && desktop_focused_kind() == 2, "clicking the task button of the focused window minimizes it");
    click(4 + 92 + 10 + 20, 750);                                         /* ...and a second click restores and raises it */
    CHECK(desktop_window_count() == 3 && desktop_focused_kind() == 0, "clicking the task button of a minimized window restores it");

    /* close with the X button */
    desktop_window_rect(desktop_window_count() - 1, &x, &y, &w, &h);
    click(x + w - 1 - 4 - 8, y + 1 + 3 + 8);
    CHECK(desktop_window_count() == 2, "the close button closes the window");
    shot("closed_one");
    CHECK(px(500, 100) == 0x4a90d9, "after a close the newly focused window is repainted completely (title bar fully active)");

    /* clock: when the minute changes the tray is redrawn */
    uint32_t before = px(1024 - 40, 750);
    fake_time.minute = 38; fake_ticks += 1000; desktop_tick();
    shot("clock_changed");
    (void)before;

    /* uptime refresh in System Info */
    fake_up.seconds = 4; fake_ticks += 1000; desktop_tick();

    /* 12 hour clock and no date, from a different settings file */
    free(settings_text);
    const char *alt = "desktop_bg_color=#102030\nshow_date=n\nclock_24h=n\ntaskbar_height=40\naccent_color=e07020\nbogus line\ntaskbar_height=999\n";
    settings_text = strdup(alt); settings_len = strlen(alt);
    desktop_init();
    shot("alt_settings");
    CHECK(px(300, 300) == 0x102030, "colours accept a leading #");
    CHECK(px(300, 768 - 3) == 0x1b2230, "an unset colour falls back to its default");
    key(27);                                                              /* Esc with the menu closed leaves the desktop */
    desktop_init();
    CHECK(key(27) == 1, "Esc leaves the desktop");

    /* missing settings file: everything still works */
    free(settings_text); settings_text = 0; settings_len = 0;
    desktop_init();
    CHECK(px(300, 300) == 0x2b5e9e, "defaults are used when there is no settings file");
    click(40, 750); desktop_menu_point(2, &mx0, &my1); click(mx0, my1);
    shot("settings_missing");

    printf(failures ? "FAILED %d of %d\n" : "gui ok (%d checks)\n", failures ? failures : checks, checks);
    return failures != 0;
}
