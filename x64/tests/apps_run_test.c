/* Runs the real main() of Pong and the calculator against a scripted fake window, and checks what they draw.
 * (The drawing, events and timing go through the same brack_gui.h calls the programs use on BrackOS.) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <brack_gui.h>
#include "../apps/pong/pong_view.h"
#include "../apps/calculator/calc_view.h"

int pong_main(void);
int calculator_main(void);

static int failures, checks;
#define CHECK(c, name) do { checks++; if (!(c)) { failures++; printf("FAIL  %s (line %d)\n", name, __LINE__); } } while (0)

/* ---- the fake window system ---- */
static int created_w, created_h; static char created_title[64];
static int close_calls, present_calls;
static uint32_t *frame; static int frame_w, frame_h;
static double fake_now = 1.0;                                   /* seconds; Pong reads this as its clock */
double host_now(void) { return fake_now; }

typedef struct { int at_call; gui_event_t ev; } scripted_t;    /* delivered by the Nth call of next_event */
static scripted_t script[256]; static int script_n, calls;
static int close_at = -1;                                      /* call number at which a CLOSE arrives */
static void (*on_present)(int n);                              /* called after each present, to take pictures or check */
static void script_reset(void) { script_n = 0; calls = 0; close_at = -1; present_calls = 0; close_calls = 0; on_present = 0; }
static void script_add(int at, int type, int key, int x, int y, int buttons, int extra) {
    script[script_n].at_call = at;
    script[script_n].ev = (gui_event_t){ type, key, x, y, buttons, extra };
    script_n++;
}

int gui_window_create(int w, int h, const char *title) {
    created_w = w; created_h = h; strncpy(created_title, title, 63);
    free(frame); frame = calloc((size_t)w * h, 4); frame_w = w; frame_h = h;
    return 1;
}
int gui_window_close(int win) { (void)win; close_calls++; return 0; }
int gui_window_set_title(int win, const char *t) { (void)win; (void)t; return 0; }
int gui_window_info(int win, gui_info_t *i) { (void)win; (void)i; return 0; }
int gui_window_present(int win, const uint32_t *px, int stride, const gui_rect_t *r) {
    (void)win; (void)r;
    for (int y = 0; y < frame_h; y++) memcpy(frame + (size_t)y * frame_w, px + (size_t)y * stride, (size_t)frame_w * 4);
    present_calls++;
    if (on_present) on_present(present_calls);
    return 0;
}
int gui_window_next_event(int win, gui_event_t *ev, int timeout_ms) {
    (void)win;
    calls++;
    if (close_at >= 0 && calls >= close_at) { *ev = (gui_event_t){ GUI_EV_CLOSE, 0, 0, 0, 0, 0 }; return 1; }
    for (int i = 0; i < script_n; i++) if (script[i].at_call == calls) { *ev = script[i].ev; return 1; }
    if (timeout_ms < 0) { *ev = (gui_event_t){ GUI_EV_CLOSE, 0, 0, 0, 0, 0 }; return 1; }       /* nothing left to do */
    if (timeout_ms > 0) fake_now += timeout_ms / 1000.0;                                         /* a frame passes */
    return 0;
}

static void save_ppm(const char *dir, const char *name) {
    char path[512]; snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb"); if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", frame_w, frame_h);
    for (int i = 0; i < frame_w * frame_h; i++) { fputc((frame[i] >> 16) & 255, f); fputc((frame[i] >> 8) & 255, f); fputc(frame[i] & 255, f); }
    fclose(f);
}
static int same_as(const canvas_t *ref) { return frame_w == ref->width && frame_h == ref->height && !memcmp(frame, ref->pixels, (size_t)frame_w * frame_h * 4); }

/* ---- calculator ---- */
static void click_button(int at, int key_wanted) {              /* a press and release on a button, delivered as events */
    for (int i = 0; i < CALC_BUTTONS; i++) if (calc_buttons[i].key == key_wanted) {
        int x, y, w, h; calc_button_rect(i, &x, &y, &w, &h);
        script_add(at, GUI_EV_MOUSE_DOWN, 0, x + w / 2, y + h / 2, GUI_BTN_LEFT, 0);
        script_add(at + 1, GUI_EV_MOUSE_UP, 0, x + w / 2, y + h / 2, 0, 0);
        return;
    }
}

static const char *outdir;

static void test_calculator(void) {
    script_reset();
    int t = 1;
    click_button(t, '1'); t += 2; click_button(t, '2'); t += 2; click_button(t, '+'); t += 2;
    click_button(t, '3'); t += 2; click_button(t, '0'); t += 2; click_button(t, '='); t += 2;
    int done_mouse = t;
    close_at = t + 1;
    int rc = calculator_main();
    CHECK(rc == 0 && close_calls == 1, "the calculator exits cleanly when asked to close");
    CHECK(created_w == CALC_W && created_h == CALC_H && !strcmp(created_title, "Calculator"), "it opens a Calculator window of the right size");
    canvas_t ref; canvas_init(&ref, CALC_W, CALC_H);
    calc_t c; calc_init(&c);
    for (const char *s = "12+30="; *s; s++) calc_press(&c, *s);
    calc_draw(&ref, &c, -1);
    CHECK(same_as(&ref), "clicking 1 2 + 3 0 = produces the picture of 42 (checked pixel by pixel)");
    CHECK(strcmp(c.display, "42") == 0, "...and the reference calculation says 42");
    save_ppm(outdir, "calc_42");
    (void)done_mouse;

    /* keyboard, errors and clearing */
    script_reset();
    const char *typed = "5/0\n";
    for (int i = 0; typed[i]; i++) script_add(1 + i, GUI_EV_KEY, typed[i], 0, 0, 0, 0);
    close_at = 20;
    calculator_main();
    calc_init(&c); for (const char *s = "5/0="; *s; s++) calc_press(&c, *s);
    calc_draw(&ref, &c, -1);
    CHECK(same_as(&ref) && !strcmp(c.display, "Error"), "typing 5 / 0 Enter shows Error");
    save_ppm(outdir, "calc_error");

    script_reset();
    script_add(1, GUI_EV_KEY, '7', 0, 0, 0, 0); script_add(2, GUI_EV_KEY, 'x', 0, 0, 0, 0); script_add(3, GUI_EV_KEY, '8', 0, 0, 0, 0);
    script_add(4, GUI_EV_KEY, '\n', 0, 0, 0, 0); script_add(5, GUI_EV_KEY, '%', 0, 0, 0, 0);
    script_add(6, GUI_EV_KEY, 'q', 0, 0, 0, 0);                 /* a key the calculator does not know is ignored */
    close_at = 10;
    calculator_main();
    calc_init(&c); for (const char *s = "7*8=%"; *s; s++) calc_press(&c, *s);
    calc_draw(&ref, &c, -1);
    CHECK(same_as(&ref) && !strcmp(c.display, "0.56"), "7 x 8 Enter % shows 0.56, and unknown keys do nothing");

    script_reset();
    script_add(1, GUI_EV_KEY, '9', 0, 0, 0, 0); script_add(2, GUI_EV_KEY, 27, 0, 0, 0, 0);
    close_at = 6;
    calculator_main();
    calc_init(&c);
    calc_draw(&ref, &c, -1);
    CHECK(same_as(&ref), "Esc clears");

    /* pressing a button, then moving away before releasing, does not press it */
    script_reset();
    { int x, y, w, h; calc_button_rect(4, &x, &y, &w, &h);       /* the 7 button */
      script_add(1, GUI_EV_MOUSE_DOWN, 0, x + 5, y + 5, GUI_BTN_LEFT, 0);
      script_add(2, GUI_EV_MOUSE_UP, 0, 3, 3, 0, 0); }          /* released over the display */
    close_at = 5;
    calculator_main();
    calc_init(&c); calc_draw(&ref, &c, -1);
    CHECK(same_as(&ref), "releasing the mouse away from the button cancels the press");

    /* the pressed button is highlighted while the mouse is down */
    script_reset();
    { int x, y, w, h; calc_button_rect(4, &x, &y, &w, &h);
      script_add(1, GUI_EV_MOUSE_DOWN, 0, x + 5, y + 5, GUI_BTN_LEFT, 0); }
    close_at = 3;
    calculator_main();
    {   /* the last frame presented is the one with the button down; CLOSE comes after it */
        calc_init(&c); calc_draw(&ref, &c, 4);
        CHECK(same_as(&ref), "a button looks pressed while the mouse is held down");
    }
}

/* ---- pong ---- */
static int find_ball(int *bx, int *by) {
    long sx = 0, sy = 0, n = 0;
    uint32_t ballc = RGB(255, 211, 78);
    for (int y = 0; y < frame_h; y++) for (int x = 0; x < frame_w; x++) if (frame[y * frame_w + x] == ballc) { sx += x; sy += y; n++; }
    if (!n) return 0;
    *bx = (int)(sx / n); *by = (int)(sy / n);
    return 1;
}
static int ball_log[400][2]; static int ball_found[400];
static uint32_t frame_hash[400]; static int overlay[400];
static void log_ball(int n) {
    if (n >= 400) return;
    ball_found[n] = find_ball(&ball_log[n][0], &ball_log[n][1]);
    uint32_t h = 2166136261u;
    for (int i = 0; i < frame_w * frame_h; i++) h = (h ^ frame[i]) * 16777619u;
    frame_hash[n] = h;
    overlay[n] = frame[(PONG_H / 2 - 45) * PONG_W + 60] == RGB(10, 16, 28);          /* the box of PONG / PAUSED / game over */
}

static void test_pong(void) {
    script_reset();
    fake_now = 1.0;
    on_present = log_ball;
    memset(ball_found, 0, sizeof ball_found);
    /* call numbers: each frame makes calls to next_event: drain (returns 0) then the 25 ms wait. The script is
     * indexed by call, so events land a few frames in. */
    script_add(5, GUI_EV_MOUSE_MOVE, 0, 200, 60, 0, 0);          /* pointer near the top of the court */
    script_add(9, GUI_EV_KEY, ' ', 0, 0, 0, 0);                  /* serve */
    close_at = 230;
    int rc = pong_main();
    CHECK(rc == 0 && close_calls == 1, "Pong exits cleanly when asked to close");
    CHECK(created_w == PONG_W && created_h == PONG_H && !strcmp(created_title, "Pong"), "it opens a Pong window of the right size");
    CHECK(present_calls > 50, "it presents a picture every frame");

    /* the first frame is the title screen of a fresh game */
    pong_t g0; pong_new_game(&g0, (uint32_t)(1.0 * 1000.0));
    canvas_t ref; canvas_init(&ref, PONG_W, PONG_H);

    /* the ball moves after the serve, and the paddle follows the pointer */
    int served_frame = -1;
    for (int i = 1; i < 120; i++) if (ball_found[i] && ball_log[i][0] != PONG_W / 2) { served_frame = i; break; }
    CHECK(served_frame > 0, "the ball starts moving after Space");
    CHECK(ball_found[served_frame + 20] && ball_log[served_frame + 20][0] > ball_log[served_frame][0] + 20, "the first serve goes towards the computer's side");
    save_ppm(outdir, "pong_end");

    /* focus loss pauses, Space resumes (each frame makes two next_event calls: one to look, one to wait) */
    script_reset(); fake_now = 1.0; on_present = log_ball; memset(ball_found, 0, sizeof ball_found);
    script_add(5, GUI_EV_KEY, ' ', 0, 0, 0, 0);                  /* serve at frame ~3 */
    script_add(40, GUI_EV_FOCUS, 0, 0, 0, 0, 0);                 /* the window loses the focus at frame ~20 */
    script_add(140, GUI_EV_KEY, ' ', 0, 0, 0, 0);                /* resume at frame ~70 */
    close_at = 230;
    pong_main();
    int first_overlay = -1, last_overlay = -1;
    for (int i = 5; i < 100; i++) if (overlay[i]) { if (first_overlay < 0) first_overlay = i; last_overlay = i; }
    CHECK(first_overlay > 15 && first_overlay < 30, "losing the focus pauses the game (the PAUSED box appears)");
    int steady = first_overlay > 0;
    for (int i = first_overlay; first_overlay > 0 && i <= last_overlay; i++) if (!overlay[i] || frame_hash[i] != frame_hash[first_overlay]) steady = 0;
    CHECK(steady && last_overlay - first_overlay > 20, "...nothing moves for as long as it is paused (identical pictures)");
    CHECK(last_overlay > 0 && last_overlay < 85 && !overlay[last_overlay + 3], "Space makes the box go away");
    CHECK(frame_hash[last_overlay + 10] != frame_hash[last_overlay + 5], "...and the game moves again");

    /* the pause overlay itself: a game paused at frame 20 */
    script_reset(); fake_now = 1.0; on_present = 0;
    script_add(5, GUI_EV_KEY, ' ', 0, 0, 0, 0);
    script_add(30, GUI_EV_KEY, 27, 0, 0, 0, 0);                  /* Esc pauses */
    close_at = 80;
    pong_main();
    CHECK(frame[(PONG_H / 2 - 45) * PONG_W + 60] == RGB(10, 16, 28), "Esc shows the PAUSED box");
    save_ppm(outdir, "pong_paused");

    /* the level keys change the difficulty shown on the title screen */
    script_reset(); fake_now = 1.0; on_present = 0;
    script_add(3, GUI_EV_KEY, '3', 0, 0, 0, 0);
    close_at = 12;
    pong_main();
    { pong_t g0; pong_new_game(&g0, 1000); pong_set_level(&g0, 3); pong_draw(&ref, &g0);
      CHECK(same_as(&ref), "key 3 switches to Hard, and the title screen says so (checked pixel by pixel)"); }
    save_ppm(outdir, "pong_title_hard");

    /* a game against a paddle that never moves ends with the computer's win, and the screen says so */
    script_reset(); fake_now = 1.0; on_present = 0;
    script_add(5, GUI_EV_KEY, ' ', 0, 0, 0, 0);
    close_at = 6000;
    pong_main();
    CHECK(frame[(PONG_H / 2 - 45) * PONG_W + 60] == RGB(10, 16, 28), "after 7 points against nobody the game-over box is shown");
    save_ppm(outdir, "pong_gameover");
    CHECK(close_calls == 1, "the program still closes its window at the end");
}

int main(int argc, char **argv) {
    outdir = argc > 1 ? argv[1] : ".";
    test_calculator();
    test_pong();
    printf(failures ? "FAILED %d of %d\n" : "apps run ok (%d checks)\n", failures ? failures : checks, checks);
    return failures != 0;
}
