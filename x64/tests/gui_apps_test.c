/* Host test of the whole application stack: the real desktop, pinned apps, window layer and event routing,
 * with a fake process table. The test plays the part of the programs (using the real Pong and Calculator
 * drawing code). Pictures are written to OUTPUT_DIR/NN_name.ppm.
 *   usage: gui_apps_test OUTPUT_DIR   (run from the repository root) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fb.h"
#include "desktop.h"
#include "gui_app.h"
#include "mouse.h"
#include "rtc.h"
#include "settings.h"
#include "input.h"
#include "sched.h"
#include "process.h"
#include <brack_gui.h>                 /* canvas drawing, as the programs use it */
#include "../apps/pong/pong_view.h"
#include "../apps/calculator/calc_view.h"

/* ---- stand-ins for the kernel ---- */
static uint64_t fake_ticks;
uint64_t timer_get_ticks(void) { return fake_ticks; }
static rtc_time_t fake_time = { .second = 5, .minute = 37, .hour = 14, .day = 22, .month = 11, .year = 2026 };
rtc_time_t rtc_get_time(void) { return fake_time; }
uptime_t rtc_get_uptime(void) { uptime_t u = { 0, 0, 12, 3 }; return u; }
static mouse_state_t fake_mouse = { .x = 512, .y = 384 };
mouse_state_t *mouse_get(void) { return &fake_mouse; }
const char *mouse_get_driver_name(void) { return "PS/2 Mouse"; }
void (*input_idle_hook)(void);
void input_wait(input_event_t *ev) { (void)ev; }
/* scripted input: events queued by the test, plus a small state machine used when desktop_run() is driven */
static input_event_t inq[64]; static int inq_h, inq_t;
static void q_push(input_event_t e) { inq[inq_t++ & 63] = e; }
static int run_mode, run_state, run_idle;
static void q_click(int x, int y) {
    q_push((input_event_t){ .type = INPUT_MOUSE_MOVE, .x = x, .y = y });
    q_push((input_event_t){ .type = INPUT_MOUSE_BUTTON, .x = x, .y = y, .buttons = 1, .changed = 1 });
    q_push((input_event_t){ .type = INPUT_MOUSE_BUTTON, .x = x, .y = y, .buttons = 0, .changed = 1 });
}
int input_poll(input_event_t *ev) {
    if (inq_h == inq_t && run_mode) {
        int x, y;
        switch (run_state) {
        case 0: { int w, h; desktop_pin_rect(0, &x, &y, &w, &h); q_click(x + w / 2, y + h / 2); run_state = 1; break; }
        case 1: if (desktop_window_count() >= 1) run_state = 2; else if (++run_idle > 100) run_state = 99; break;
        case 2: q_click(40, 750); run_state = 3; break;
        case 3: desktop_menu_point(3, &x, &y); q_click(x, y); run_state = 4; break;
        case 99: q_push((input_event_t){ .type = INPUT_KEY, .key = 27 }); run_state = 100; break;     /* the program never ran: leave */
        default: break;
        }
    }
    if (inq_h != inq_t) { *ev = inq[inq_h++ & 63]; return 1; }
    return 0;
}
uint32_t pmm_total_frames(void) { return 131072; }
uint32_t pmm_free_frame_count(void) { return 120000; }
int kbrkf_mounted(void) { return 1; }
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }
void serial_print(const char *s) { (void)s; }
const void *multiboot_find_tag(uint32_t type) { (void)type; return 0; }
int copy_from_user(void *dst, uint64_t src, size_t n) { memcpy(dst, (const void *)(uintptr_t)src, n); return 0; }

/* processes */
static task_t tasks[32];
static int next_pid = 100, spawned, kills, last_killed, spawn_fail, sim_pending_pid, cpu_slices, sleep_calls;
static char spawn_log[8][96];
task_t *task_by_pid(int pid) { for (int i = 0; i < 32; i++) if (tasks[i].state != TASK_UNUSED && tasks[i].pid == pid) return &tasks[i]; return 0; }
static task_t *new_task(void) { for (int i = 0; i < 32; i++) if (tasks[i].state == TASK_UNUSED) { memset(&tasks[i], 0, sizeof tasks[i]); tasks[i].state = TASK_RUNNING; tasks[i].pid = next_pid++; return &tasks[i]; } return 0; }
int proc_spawn(const char *path, int argc, char *const argv[], int verbose) {
    (void)argc; (void)argv; (void)verbose;
    if (spawn_fail) return spawn_fail;
    if (spawned < 8) strncpy(spawn_log[spawned], path, 95);
    spawned++;
    int pid = new_task()->pid;
    if (run_mode) sim_pending_pid = pid;                  /* the driven test: the program opens its window when it gets the CPU */
    return pid;
}
int task_wait(int pid, int *st, int nohang) { (void)nohang; task_t *t = task_by_pid(pid); if (!t) return -1; if (t->state != TASK_ZOMBIE) return 0; *st = t->exit_status; t->state = TASK_UNUSED; return pid; }
int sched_kill(int pid) { task_t *t = task_by_pid(pid); if (!t) return -1; t->state = TASK_ZOMBIE; kills++; last_killed = pid; return 0; }
static void other_tasks(void) {                          /* what runs while the desktop is not running */
    if (sim_pending_pid) { gui_app_create(sim_pending_pid, 200, 150, 0, "Sim"); sim_pending_pid = 0; cpu_slices++; }
}
void sched_sleep_ticks(uint64_t n) { fake_ticks += n; sleep_calls++; other_tasks(); }
void sched_yield(void) { other_tasks(); }
static int settings_set_calls, settings_set_fail; static char last_key[48], last_val[48], last_file[48];
int settings_set(const char *file, const char *key, const char *value) {
    settings_set_calls++; strncpy(last_file, file, 47); strncpy(last_key, key, 47); strncpy(last_val, value, 47); return settings_set_fail ? -5 : 0;
}
static void exit_task(int pid) { task_t *t = task_by_pid(pid); if (t) t->state = TASK_ZOMBIE; }
static void exit_with(int pid, int status) { task_t *t = task_by_pid(pid); if (t) { t->exit_status = status; t->state = TASK_ZOMBIE; } }

/* settings files: the real ones from the repository */
static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    char *b = malloc(8192); size_t n = fread(b, 1, 8191, f); fclose(f); b[n] = 0; return b;
}
static int open_from(settings_file_t *f, const char *real_path) {
    f->text = slurp(real_path); f->len = f->text ? strlen(f->text) : 0; return f->text ? 0 : -1;
}
int settings_open(settings_file_t *f, const char *file) {
    if (!strcmp(file, "OS/desktop")) return open_from(f, "settings/OS/desktop.txt");
    if (!strcmp(file, "OS/taskbar")) return open_from(f, "settings/OS/taskbar.txt");
    f->text = 0; f->len = 0; return -1;
}
int settings_open_path(settings_file_t *f, const char *path) {
    if (!strcmp(path, "/apps/pong/app.txt")) return open_from(f, "apps/pong/app.txt");
    if (!strcmp(path, "/apps/calculator/app.txt")) return open_from(f, "apps/calculator/app.txt");
    f->text = 0; f->len = 0; return -1;
}
void settings_close(settings_file_t *f) { free(f->text); f->text = 0; f->len = 0; }

/* ---- helpers ---- */
static const char *outdir; static int failures, checks, shot_no;
#define CHECK(c, name) do { checks++; if (!(c)) { failures++; printf("FAIL  %s (line %d)\n", name, __LINE__); } } while (0)

static void shot(const char *name) {
    char path[512]; snprintf(path, sizeof path, "%s/%02d_%s.ppm", outdir, ++shot_no, name);
    FILE *f = fopen(path, "wb"); if (!f) return;
    fprintf(f, "P6\n%u %u\n255\n", fb.width, fb.height);
    for (uint32_t y = 0; y < fb.height; y++) for (uint32_t x = 0; x < fb.width; x++) {
        uint32_t p = fb.draw[y * (fb.pitch / 4) + x]; fputc((p >> 16) & 255, f); fputc((p >> 8) & 255, f); fputc(p & 255, f);
    }
    fclose(f);
}
static uint32_t px(int x, int y) { return fb.draw[(size_t)y * (fb.pitch / 4) + (size_t)x] & 0xFFFFFF; }

static int mx, my, buttons;
static int ev_move(int x, int y) { mx = x; my = y; fake_mouse.x = x; fake_mouse.y = y; input_event_t e = { .type = INPUT_MOUSE_MOVE, .x = x, .y = y, .buttons = (uint8_t)buttons }; return desktop_handle_event(&e); }
static void ev_down(void) { buttons |= 1; input_event_t e = { .type = INPUT_MOUSE_BUTTON, .x = mx, .y = my, .buttons = 1, .changed = 1 }; desktop_handle_event(&e); }
static void ev_up(void) { buttons &= ~1; input_event_t e = { .type = INPUT_MOUSE_BUTTON, .x = mx, .y = my, .buttons = 0, .changed = 1 }; desktop_handle_event(&e); }
static void click(int x, int y) { ev_move(x, y); ev_down(); ev_up(); }
static int key(char c) { input_event_t e = { .type = INPUT_KEY, .key = c }; return desktop_handle_event(&e); }
static void tick(void) { fake_ticks += 60; desktop_tick(); }

/* the programs' side */
static gui_event_t last_ev[128];
static int drain(int pid, long h) {                    /* collect the queued events into last_ev; returns how many */
    int n = 0; gui_event_t e;
    while (n < 128 && gui_app_poll_event(pid, h, &e) == 1) last_ev[n++] = e;
    return n;
}
static int has_event(int n, int type) { for (int i = 0; i < n; i++) if (last_ev[i].type == type) return 1; return 0; }

static void top_window(int *x, int *y, int *w, int *h) { desktop_window_rect(desktop_window_count() - 1, x, y, w, h); }
static void click_pin(int i) { int x, y, w, h; desktop_pin_rect(i, &x, &y, &w, &h); click(x + w / 2, y + h / 2); }
static void click_close(void) { int x, y, w, h; top_window(&x, &y, &w, &h); click(x + w - 1 - 4 - 8, y + 1 + 3 + 8); }

int main(int argc, char **argv) {
    outdir = argc > 1 ? argv[1] : ".";
    fb.width = 1024; fb.height = 768; fb.pitch = 1024 * 4; fb.bpp = 32;
    fb.red_pos = 16; fb.red_size = 8; fb.green_pos = 8; fb.green_size = 8; fb.blue_pos = 0; fb.blue_size = 8;
    fb.available = 1; fb.double_buffered = 0;
    fb.buffer = calloc((size_t)fb.pitch * fb.height, 1); fb.draw = fb.buffer;
    fb_reset_clip();

    /* the desktop is not running: programs cannot get windows */
    CHECK(gui_app_create(50, 100, 100, 0, "x") == -19, "no window without the desktop (ENODEV)");

    desktop_init();
    CHECK(desktop_pin_count() == 2, "two apps are pinned (pong and calculator)");
    int p0x, p0y, p0w, p0h, p1x, p1y, p1w, p1h;
    desktop_pin_rect(0, &p0x, &p0y, &p0w, &p0h); desktop_pin_rect(1, &p1x, &p1y, &p1w, &p1h);
    CHECK(p1x > p0x + p0w - 1 && p0y >= 768 - 32 && p0h > 16, "pins sit side by side on the taskbar");
    CHECK(px(p0x + 5, p0y + 5) != 0x1b2230 && px(p1x + p1w / 2, p1y + 3 + 4) != 0x1b2230, "both icons are drawn");
    shot("pins");

    /* start Pong from its pin */
    click_pin(0);
    CHECK(spawned == 1 && !strcmp(spawn_log[0], "/apps/pong/pong"), "clicking the Pong pin starts /apps/pong/pong");
    int pong_pid = next_pid - 1;
    click_pin(0);
    CHECK(spawned == 1, "clicking the pin of a running program does not start it again");
    CHECK(px(p0x + 6, 768 - 2) == 0x4a90d9, "a bar under the icon shows that it runs");

    /* the program asks for a window */
    long hp = gui_app_create(pong_pid, PONG_W, PONG_H, 0, "Pong");
    CHECK(hp > 0, "gui_app_create returns a handle");
    CHECK(desktop_window_count() == 0, "the window appears when the desktop next looks (not in the system call)");
    tick();
    CHECK(desktop_window_count() == 1 && desktop_focused_kind() == 3, "the desktop adopts the window and focuses it");
    int n = drain(pong_pid, hp);
    CHECK(has_event(n, GUI_EV_FOCUS) && last_ev[0].extra == 1, "the program is told it has the focus");
    CHECK(desktop_task_button_count() == 0, "a pinned program has no extra task button");

    /* the picture reaches the screen */
    uint32_t *buf = malloc((size_t)PONG_W * PONG_H * 4);
    for (int i = 0; i < PONG_W * PONG_H; i++) buf[i] = 0x336699;
    CHECK(gui_app_present(pong_pid, hp, (uint64_t)(uintptr_t)buf, PONG_W * 4, NULL) == 0, "present");
    tick();
    int wx, wy, ww, wh; top_window(&wx, &wy, &ww, &wh);
    int cx = wx + 1, cy = wy + 23;
    CHECK(ww == PONG_W + 2 && wh == PONG_H + 24, "the window is the drawing area plus the title bar and frame");
    CHECK(px(cx + 100, cy + 100) == 0x336699 && px(cx + PONG_W - 1, cy + PONG_H - 1) == 0x336699, "presented pixels show in the window");
    CHECK(px(cx - 1, cy + 100) == 0x10151F, "the frame is around the drawing area");

    /* a partial update changes only that part */
    for (int y = 10; y < 30; y++) for (int x = 10; x < 30; x++) buf[y * PONG_W + x] = 0xFF0000;
    for (int y = 100; y < 120; y++) for (int x = 100; x < 120; x++) buf[y * PONG_W + x] = 0x00FF00;
    gui_rect_t rect = { 10, 10, 20, 20 };
    gui_app_present(pong_pid, hp, (uint64_t)(uintptr_t)buf, PONG_W * 4, &rect);
    tick();
    CHECK(px(cx + 15, cy + 15) == 0xFF0000, "the presented rectangle is updated");
    CHECK(px(cx + 105, cy + 105) == 0x336699, "pixels outside the rectangle are not touched");

    /* the real Pong picture */
    canvas_t cv; canvas_init(&cv, PONG_W, PONG_H);
    pong_t game; pong_new_game(&game, 5);
    pong_draw(&cv, &game);
    gui_app_present(pong_pid, hp, (uint64_t)(uintptr_t)cv.pixels, PONG_W * 4, NULL);
    tick();
    shot("pong_title");
    pong_action(&game);
    for (int i = 0; i < 40; i++) pong_step(&game, 1.0 / 60, 100, 0);
    pong_draw(&cv, &game);
    gui_app_present(pong_pid, hp, (uint64_t)(uintptr_t)cv.pixels, PONG_W * 4, NULL);
    tick();
    shot("pong_playing");

    /* mouse and keyboard reach the program with window-relative coordinates */
    drain(pong_pid, hp);
    ev_move(cx + 100, cy + 50);
    n = drain(pong_pid, hp);
    CHECK(n == 1 && last_ev[0].type == GUI_EV_MOUSE_MOVE && last_ev[0].x == 100 && last_ev[0].y == 50, "mouse movement over the window arrives with window coordinates");
    ev_down();
    n = drain(pong_pid, hp);
    CHECK(n == 1 && last_ev[0].type == GUI_EV_MOUSE_DOWN && last_ev[0].x == 100 && last_ev[0].y == 50 && (last_ev[0].buttons & 1), "button press");
    ev_move(cx + 5000 % 400, cy + 200);
    ev_move(1000, 700);                                     /* dragging outside the window still reaches the program */
    n = drain(pong_pid, hp);
    CHECK(n == 2 && last_ev[1].x == 1000 - cx && last_ev[1].y == 700 - cy, "while a button is held the program keeps getting the mouse, even outside its window");
    ev_up();
    n = drain(pong_pid, hp);
    CHECK(n == 1 && last_ev[0].type == GUI_EV_MOUSE_UP, "button release");
    ev_move(1000, 700); ev_move(900, 600);
    CHECK(drain(pong_pid, hp) == 0, "after the release, movement outside the window is not sent");
    key('w');
    n = drain(pong_pid, hp);
    CHECK(n == 1 && last_ev[0].type == GUI_EV_KEY && last_ev[0].key == 'w', "keys go to the focused program");
    CHECK(key(27) == 0, "Esc goes to the program and does not leave the desktop");
    n = drain(pong_pid, hp);
    CHECK(n == 1 && last_ev[0].key == 27, "...the program receives the Esc key");
    key((char)0x11);
    n = drain(pong_pid, hp);
    CHECK(n == 1 && last_ev[0].key == 0x11, "special keys arrive as their codes");

    /* a second program: the calculator */
    click_pin(1);
    CHECK(spawned == 2 && !strcmp(spawn_log[1], "/apps/calculator/calculator"), "the Calculator pin starts the calculator");
    int calc_pid = next_pid - 1;
    long hc = gui_app_create(calc_pid, CALC_W, CALC_H, 0, "Calculator");
    tick();
    CHECK(desktop_window_count() == 2 && desktop_focused_kind() == 3, "second program window opens");
    n = drain(pong_pid, hp);
    CHECK(has_event(n, GUI_EV_FOCUS) && last_ev[n - 1].extra == 0, "the first program is told it lost the focus");
    drain(calc_pid, hc);
    canvas_t cc; canvas_init(&cc, CALC_W, CALC_H);
    calc_t calc; calc_init(&calc);
    const char *seq = "12+30";
    for (const char *s = seq; *s; s++) calc_press(&calc, *s);
    calc_draw(&cc, &calc, -1);
    gui_app_present(calc_pid, hc, (uint64_t)(uintptr_t)cc.pixels, CALC_W * 4, NULL);
    tick();
    shot("two_apps");
    CHECK(desktop_task_button_count() == 0, "both pinned programs are reached through their pins");

    /* a built-in window does get a task button */
    { int mx, my_; click(40, 750); desktop_menu_point(0, &mx, &my_); click(mx, my_); }          /* Start, About */
    CHECK(desktop_window_count() == 3 && desktop_task_button_count() == 1, "built-in windows still use task buttons");
    shot("about_over_apps");

    /* pins show, hide and focus their windows */
    click_pin(0);
    CHECK(desktop_focused_kind() == 3 && !desktop_window_minimized(desktop_window_count() - 1), "clicking the pin of a running program raises its window");
    click_pin(0);
    int minimized = 0; for (int i = 0; i < desktop_window_count(); i++) minimized += desktop_window_minimized(i);
    CHECK(minimized == 1, "clicking the pin of the focused program minimizes its window");
    click_pin(0);
    minimized = 0; for (int i = 0; i < desktop_window_count(); i++) minimized += desktop_window_minimized(i);
    CHECK(minimized == 0 && desktop_focused_kind() == 3, "a third click brings it back");
    shot("pong_in_front");

    /* A: the close button asks, and a well-behaved program closes itself */
    drain(pong_pid, hp);
    click_close();
    n = drain(pong_pid, hp);
    CHECK(has_event(n, GUI_EV_CLOSE), "the close button sends the program a CLOSE event");
    CHECK(desktop_window_count() == 3 && kills == 0, "...and does not kill it");
    CHECK(gui_app_close(pong_pid, hp) == 0, "the program closes its window");
    tick();
    CHECK(desktop_window_count() == 2, "the window disappears");
    CHECK(gui_app_present(pong_pid, hp, (uint64_t)(uintptr_t)buf, PONG_W * 4, NULL) == -9, "the old handle stops working (EBADF)");
    CHECK(gui_app_poll_event(pong_pid, hp, &last_ev[0]) == -9, "...for events too");
    exit_task(pong_pid);
    tick();
    CHECK(px(p0x + 6, 768 - 2) != 0x4a90d9, "after the program has exited its pin shows it is not running");

    /* B: a program that ignores the close button is ended after 3 seconds */
    click_pin(1);                                            /* bring the calculator to the front */
    drain(calc_pid, hc);
    click_close();
    n = drain(calc_pid, hc);
    CHECK(has_event(n, GUI_EV_CLOSE) && kills == 0, "close button on the calculator: CLOSE event, program still alive");
    fake_ticks += 200; desktop_tick();
    CHECK(kills == 0 && desktop_window_count() == 2, "after 2 seconds it is still given time");
    fake_ticks += 150; desktop_tick();
    CHECK(kills == 1 && last_killed == calc_pid, "after 3 seconds the program is ended");
    tick();
    CHECK(desktop_window_count() == 1, "and its window is removed");
    CHECK(gui_app_present(calc_pid, hc, (uint64_t)(uintptr_t)cc.pixels, CALC_W * 4, NULL) == -9, "its handle is dead");
    tick();

    /* C: clicking close twice ends the program at once */
    click_pin(0);
    int pong2 = next_pid - 1;
    long hp2 = gui_app_create(pong2, PONG_W, PONG_H, 0, "Pong");
    tick();
    CHECK(spawned == 3 && desktop_window_count() == 2, "Pong can be started again after it exited");
    click_close(); click_close();
    CHECK(kills == 2 && last_killed == pong2, "a second click on the close button ends the program at once");
    tick();
    CHECK(desktop_window_count() == 1, "window removed after the program was ended");
    (void)hp2;

    /* D: a program that exits without closing its window */
    click_pin(1);
    int calc2 = next_pid - 1;
    long hc2 = gui_app_create(calc2, CALC_W, CALC_H, 0, "Calculator");
    tick();
    CHECK(desktop_window_count() == 2, "calculator window opens again");
    exit_task(calc2);
    tick();
    CHECK(desktop_window_count() == 1, "when a program exits, its window goes with it");
    CHECK(gui_app_info(calc2, hc2, (int32_t[8]){0}) == -9, "and the handle is dead");
    tick();

    /* handles belong to one program; sizes and counts are limited */
    click_pin(0);
    int owner = next_pid - 1;
    long h1 = gui_app_create(owner, 200, 150, 0, "Mine");
    CHECK(h1 > 0 && gui_app_present(owner + 77, h1, (uint64_t)(uintptr_t)buf, 800, NULL) == -9, "another process cannot use my handle");
    CHECK(gui_app_close(owner + 77, h1) == -9 && gui_app_set_title(owner + 77, h1, "x") == -9 && gui_app_poll_event(owner + 77, h1, &last_ev[0]) == -9, "...to close, rename or read it either");
    int32_t info[8];
    CHECK(gui_app_info(owner, h1, info) == 0 && info[0] == 200 && info[1] == 150 && info[3] == 1024 && info[4] == 768, "gui_app_info reports sizes");
    CHECK(gui_app_create(owner, 10, 10, 0, "x") == -22 && gui_app_create(owner, 5000, 100, 0, "x") == -22 && gui_app_create(owner, 1024, 768, 0, "x") > 0, "sizes: too small and too big are refused, the full screen is fine");
    CHECK(gui_app_create(owner, 100, 100, 0, "x") > 0 && gui_app_create(owner, 100, 100, 0, "x") > 0, "a program can have several windows");
    CHECK(gui_app_create(owner, 100, 100, 0, "x") == -24, "...but at most four (EMFILE)");
    gui_rect_t bad = { -50, -50, 100000, 100000 };
    CHECK(gui_app_present(owner, h1, (uint64_t)(uintptr_t)buf, 200 * 4, &bad) == 0, "a region larger than the window is cut to fit");
    CHECK(gui_app_present(owner, h1, (uint64_t)(uintptr_t)buf, 100, NULL) == -22, "a stride smaller than a row is refused");
    CHECK(gui_app_set_title(owner, h1, "Renamed") == 0, "set title");
    tick();
    shot("windows_and_limits");

    /* the queue: lots of mouse moves never lose keys */
    {
        for (int i = 0; i < 4; i++) { gui_event_t e; while (gui_app_poll_event(owner, h1, &e) == 1) {} }
        gui_app_slot((int)(h1 & 0xFF) - 1)->focused = 1;
        int slot = (int)(h1 & 0xFF) - 1;
        gui_event_t mv = { GUI_EV_MOUSE_MOVE, 0, 1, 1, 0, 0 };
        for (int i = 0; i < 500; i++) gui_app_post(slot, &mv);
        gui_event_t k = { GUI_EV_KEY, 'k', 0, 0, 0, 0 };
        for (int i = 0; i < 10; i++) gui_app_post(slot, &k);
        int keys = 0, total = 0; gui_event_t e;
        while (gui_app_poll_event(owner, h1, &e) == 1) { total++; if (e.type == GUI_EV_KEY) keys++; }
        CHECK(total <= 64 && keys == 10, "a full queue drops mouse moves first and keeps the keys");
    }

    /* leaving the desktop ends every program */
    int before_kills = kills;
    desktop_shutdown_apps();
    CHECK(kills > before_kills, "shutting the desktop down ends the running programs");
    int all_free = 1; for (int i = 0; i < GUI_MAX_APPS; i++) if (gui_app_slot(i)->state != GUI_SLOT_FREE) all_free = 0;
    CHECK(all_free, "...and frees every window slot");
    CHECK(gui_app_create(owner, 100, 100, 0, "x") == -19, "no new windows after the desktop ended");

    /* when the screen is full of windows, a program's request is refused cleanly */
    desktop_init();
    for (int i = 0; i < 3; i++) { int mx, my_; click(40, 750); desktop_menu_point(i, &mx, &my_); click(mx, my_); }
    CHECK(desktop_window_count() == 3, "three built-in windows open");
    long hs[6]; int pids6[6];
    for (int i = 0; i < 6; i++) { pids6[i] = new_task()->pid; hs[i] = gui_app_create(pids6[i], 100, 100, 0, "w"); tick(); }
    CHECK(desktop_window_count() == 8, "windows fill up to the limit of eight");
    CHECK(gui_app_present(pids6[5], hs[5], (uint64_t)(uintptr_t)buf, 400, NULL) == -9, "the program that did not get a window is told its handle is dead");
    tick();
    int slots_used = 0; for (int i = 0; i < GUI_MAX_APPS; i++) if (gui_app_slot(i)->state != GUI_SLOT_FREE) slots_used++;
    CHECK(slots_used == 5, "its slot was freed again");
    desktop_shutdown_apps();


    /* ================= polish and the CPU-yield bug ================= */

    /* The desktop loop must give programs CPU time. The kernel does not interrupt kernel code, so a loop that
     * waits with "hlt" starves every program it starts; that was why clicking an app did nothing. */
    {
        run_mode = 1; run_state = 0; run_idle = 0; inq_h = inq_t = 0; cpu_slices = 0; sleep_calls = 0; spawn_fail = 0;
        int spawned_before = spawned, kills_before = kills;
        desktop_run();
        run_mode = 0;
        CHECK(spawned == spawned_before + 1, "driving desktop_run: clicking the pin starts the program");
        CHECK(sleep_calls > 0, "the desktop sleeps between events so other programs can run");
        CHECK(cpu_slices == 1, "the program got the CPU and could ask for its window");
        CHECK(run_state >= 4 && run_state != 100, "its window appeared and the test could leave through the Start menu");
        CHECK(kills > kills_before, "leaving the desktop ended the program");
    }

    desktop_init();
    /* Start menu lists the pinned apps */
    {
        int mx, my_, x2, y2;
        click(40, 750);
        desktop_menu_point(10, &mx, &my_); desktop_menu_point(11, &x2, &y2);
        CHECK(my_ > 0 && y2 > my_ && px(mx - 30, my_) != 0x2b5e9e, "the Start menu lists Pong and Calculator with icons");
        shot("menu_with_apps");
        int before = spawned;
        click(mx, my_);
        CHECK(spawned == before + 1 && !desktop_menu_is_open(), "choosing an app in the Start menu starts it and closes the menu");
        int pid = next_pid - 1;
        gui_app_create(pid, 100, 100, 0, "Pong"); tick();
        CHECK(desktop_window_count() == 1, "its window opens");
        click(40, 750); desktop_menu_point(10, &mx, &my_); click(mx, my_);
        CHECK(spawned == before + 1, "choosing a running app does not start a second copy");
        exit_task(pid); tick(); tick();
    }

    /* hover: the icon lights up and a tooltip names it */
    {
        int bx, by, bw, bh; desktop_pin_rect(0, &bx, &by, &bw, &bh);
        uint32_t idle = px(bx + 2, by + 2);
        ev_move(bx + bw / 2, by + bh / 2);
        uint32_t lit = px(bx + 2, by + 2);
        CHECK(lit != idle, "the pin lights up under the pointer");
        int tipx = bx + (bw - 48) / 2 + 2, tipy = 768 - 32 - 28 + 3;
        CHECK(px(tipx, tipy) == 0x252c3a, "a tooltip with the app's name appears above it");
        shot("tooltip");
        ev_move(600, 300);
        CHECK(px(bx + 2, by + 2) == idle && px(tipx, tipy) == 0x2b5e9e, "both go away when the pointer leaves");
    }

    /* a program that cannot be started, or dies at once, is explained */
    {
        spawn_fail = -2;
        click_pin(0);
        CHECK(desktop_toast_active() && strstr(desktop_toast_text(), "Could not start Pong") && strstr(desktop_toast_text(), "not found"), "a program that cannot be found: a message says so");
        shot("toast");
        fake_ticks += 500; desktop_tick();
        CHECK(!desktop_toast_active(), "the message goes away by itself");
        spawn_fail = -8; click_pin(1);
        CHECK(desktop_toast_active() && strstr(desktop_toast_text(), "not a valid program"), "a file that is not a program: a message says so");
        spawn_fail = 0;
        fake_ticks += 500; desktop_tick();

        click_pin(0);
        int pid = next_pid - 1;
        tick(); tick();                                                    /* the desktop notices it runs */
        exit_with(pid, 3 << 8);                                            /* it exits with code 3 and never opened a window */
        tick(); tick();
        CHECK(desktop_toast_active() && strstr(desktop_toast_text(), "stopped before opening a window") && strstr(desktop_toast_text(), "code 3"), "a program that exits without a window is reported, with its code");
        fake_ticks += 500; desktop_tick();
        click_pin(0);
        pid = next_pid - 1;
        tick(); tick();
        exit_with(pid, 11);                                                /* killed by signal 11 */
        tick(); tick();
        CHECK(desktop_toast_active() && strstr(desktop_toast_text(), "crashed before opening a window"), "a crash is reported as a crash");
        fake_ticks += 500; desktop_tick();
        click_pin(1);
        pid = next_pid - 1;
        gui_app_create(pid, 100, 100, 0, "Calculator"); tick(); tick(); tick();
        exit_with(pid, 0);
        tick(); tick();
        CHECK(!desktop_toast_active(), "a program that opened a window and then exited normally is not reported");
        tick();
    }

    /* Esc closes a system window; it leaves the desktop only when nothing is open */
    desktop_init();
    {
        int mx, my_;
        click(40, 750); desktop_menu_point(0, &mx, &my_); click(mx, my_);
        CHECK(desktop_window_count() == 1, "About is open");
        CHECK(key(27) == 0 && desktop_window_count() == 0, "Esc closes the system window instead of leaving the desktop");
        CHECK(key(27) == 1, "Esc with nothing open leaves the desktop");
    }

    /* the Settings window changes real settings, at once */
    desktop_init();
    {
        int mx, my_, x, y;
        click(40, 750); desktop_menu_point(2, &mx, &my_); click(mx, my_);
        CHECK(desktop_window_count() == 1, "Settings opens");
        shot("settings_window");
        settings_set_calls = 0;
        desktop_settings_point(2, 0, 1, &x, &y); click(x, y);                         /* background: second swatch (green) */
        CHECK(px(900, 300) == 0x1f7a5c, "choosing a background colour changes the desktop at once");
        CHECK(settings_set_calls == 1 && !strcmp(last_key, "desktop_bg_color") && !strcmp(last_val, "1f7a5c"), "...and saves it as desktop_bg_color=1f7a5c");
        desktop_settings_point(2, 1, 4, &x, &y); click(x, y);                         /* accent colour: orange */
        CHECK(!strcmp(last_key, "accent_color") && !strcmp(last_val, "c9822b") && px(30, 750) == 0xc9822b, "the accent colour changes the Start button");
        desktop_settings_point(0, 6, 0, &x, &y); click(x, y);                         /* show date: off */
        CHECK(!strcmp(last_key, "show_date") && !strcmp(last_val, "n"), "a Yes/No control toggles and saves y or n");
        desktop_settings_point(0, 6, 0, &x, &y); click(x, y);
        CHECK(!strcmp(last_val, "y"), "...and back");
        desktop_settings_point(1, 4, 0, &x, &y); click(x, y);                         /* taskbar height: + */
        CHECK(!strcmp(last_key, "taskbar_height") && !strcmp(last_val, "36") && px(600, 768 - 34) == 0x1b2230, "the taskbar height goes up by 4 and the taskbar grows");
        for (int i = 0; i < 20; i++) { desktop_settings_point(1, 4, 0, &x, &y); click(x, y); }
        CHECK(!strcmp(last_val, "64"), "the height stops at 64");
        for (int i = 0; i < 20; i++) { desktop_settings_point(0, 4, 0, &x, &y); click(x, y); }
        CHECK(!strcmp(last_val, "24"), "...and at 24");
        shot("settings_changed");
        int calls = settings_set_calls;
        desktop_settings_point(3, 0, 0, &x, &y); click(x, y);                         /* Reset to defaults */
        CHECK(settings_set_calls > calls && px(900, 300) == 0x2b5e9e && px(30, 750) == 0x4a90d9 && px(600, 745) == 0x1b2230 && px(600, 768 - 34) == 0x2b5e9e, "Reset to defaults puts everything back (colours and taskbar height)");
        desktop_settings_point(0, 8, 0, &x, &y); click(x, y);                         /* Open at startup: on */
        CHECK(!strcmp(last_file, "OS/system") && !strcmp(last_key, "boot_to_desktop") && !strcmp(last_val, "y"), "\"Open at startup\" is saved in OS/system as boot_to_desktop=y");
        desktop_settings_point(0, 8, 0, &x, &y); click(x, y);
        settings_set_fail = -5;
        desktop_settings_point(2, 0, 1, &x, &y); click(x, y);
        CHECK(px(900, 300) == 0x1f7a5c && desktop_toast_active() && strstr(desktop_toast_text(), "could not be saved"), "if saving fails the change still applies and a message says it was not saved");
        settings_set_fail = 0;
    }

    free(buf); canvas_free(&cv); canvas_free(&cc);
    printf(failures ? "FAILED %d of %d\n" : "gui apps ok (%d checks)\n", failures ? failures : checks, checks);
    return failures != 0;
}
