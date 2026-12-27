#include "desktop.h"
#include "fb.h"
#include "font.h"
#include "cursor.h"
#include "mouse.h"
#include "keyboard.h"
#include "rtc.h"
#include "timer.h"
#include "settings.h"
#include "version.h"
#include "pmm.h"
#include "brkf_kernel.h"
#include "gui_app.h"
#include "pinned.h"
#include "icons.h"
#include "sched.h"

/* ---------- constants ---------- */

#define MAX_WIN      8
#define TITLE_H      24
#define BTN_SZ       16
#define START_W      92
#define MENU_W       224
#define MENU_ITEM_H  28
#define MENU_SEP_H   9

typedef enum { APP_ABOUT = 0, APP_SYSINFO, APP_SETTINGS, APP_CLIENT } app_t;      /* APP_CLIENT: a window of a program */

typedef struct {
    int used;
    app_t kind;
    int x, y, w, h;
    int minimized;
    char title[40];
    int app_slot;                /* APP_CLIENT: index in the gui_app table */
    uint64_t close_deadline;     /* APP_CLIENT: the close button was clicked; kill the program if it is still here at this tick */
} gwin_t;

enum { M_APP, M_ABOUT, M_SYSINFO, M_SETTINGS, M_SEP, M_EXIT };
typedef struct { int id; int pin; char label[32]; } menu_entry_t;
#define MAX_MENU (MAX_PINS + 8)
static menu_entry_t menu[MAX_MENU];                 /* rebuilt whenever the desktop starts */
static int menu_n;

/* ---------- state ---------- */

static int active;
static int cur_x, cur_y;                       /* mouse pointer */
static int scr_w, scr_h;
static int tb_h, tb_y;                         /* taskbar height and top edge */
static int arrow_mouse = 1;       /* arrow keys move the pointer */
static int show_clock, show_date, clock_24h;
static int boot_to_desktop;                    /* OS/system: open the desktop at startup */

/* colours as 0xRRGGBB */
static uint32_t c_bg, c_bar, c_bar_text, c_accent;
static uint32_t c_bar_hi, c_btn, c_menu_bg, c_win_bg, c_win_text, c_win_dim, c_title_off, c_title_off_text, c_border;

static gwin_t wins[MAX_WIN];
static int zlist[MAX_WIN];                     /* window slots from the bottom of the stack to the top */
static int znum;

static int menu_open, menu_hot = -1;
static int drag_win = -1, drag_ox, drag_oy;
static int app_capture = -1;                   /* window that gets mouse events while a button is held down */
static int want_exit;
static char toast_text[100];                   /* a short message above the taskbar */
static uint64_t toast_until;                   /* tick at which it goes away; 0 = none shown */
static int hover_kind, hover_idx;              /* what the pointer is over on the taskbar: 0 nothing, 1 Start, 2 pin, 3 task button */
static int pin_had_window[MAX_PINS];           /* did the program started from this pin ever open a window? */

static int clip_x0, clip_y0, clip_x1, clip_y1;

static uint64_t next_check;
static int last_minute = -1, last_day = -1, last_uptime_s = -1;
static int last_pin_mask = -1;                  /* which pinned programs were running when the taskbar was last drawn */

/* ---------- small helpers ---------- */

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

static void scopy(char *dst, const char *src, int cap) {
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static void scat(char *dst, const char *src, int cap) {
    int n = slen(dst), i = 0;
    while (n + i < cap - 1 && src[i]) { dst[n + i] = src[i]; i++; }
    dst[n + i] = 0;
}

static void scat_u(char *dst, unsigned long v, int cap) {
    char t[24]; int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    char r[24]; int k = 0;
    while (n) r[k++] = t[--n];
    r[k] = 0;
    scat(dst, r, cap);
}

static void scat_2(char *dst, unsigned v, int cap) {
    char t[3] = { (char)('0' + (v / 10) % 10), (char)('0' + v % 10), 0 };
    scat(dst, t, cap);
}

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

static uint32_t fbc(uint32_t rgb) {
    return fb_make_color((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
}

static uint32_t shade(uint32_t rgb, int d) {
    int r = (int)((rgb >> 16) & 255) + d, g = (int)((rgb >> 8) & 255) + d, b = (int)(rgb & 255) + d;
    r = r < 0 ? 0 : (r > 255 ? 255 : r);
    g = g < 0 ? 0 : (g > 255 ? 255 : g);
    b = b < 0 ? 0 : (b > 255 ? 255 : b);
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static void fill(int x, int y, int w, int h, uint32_t rgb) { fb_fill_rect(x, y, w, h, fbc(rgb)); }

static void text(int x, int y, const char *s, uint32_t fg, uint32_t bg) { font_draw_string(x, y, s, fbc(fg), fbc(bg)); }
static void text_bold(int x, int y, const char *s, uint32_t fg, uint32_t bg) {
    text(x, y, s, fg, bg);
    /* second pass one pixel to the right, without a background, makes the strokes thicker */
    for (int i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= FONT_CHAR_COUNT) continue;
        for (int gy = 0; gy < FONT_HEIGHT; gy++)
            for (int gx = 0; gx < FONT_WIDTH; gx++)
                if (font_data[c][gy] & (1 << (7 - gx))) fb_set_pixel(x + i * FONT_WIDTH + gx + 1, y + gy, fbc(fg));
    }
}

/* Draw s in at most `max` characters; longer text ends in "~" */
static void text_fit(int x, int y, const char *s, int max, uint32_t fg, uint32_t bg) {
    char buf[96];
    if (max < 1) return;
    if (max > 95) max = 95;
    int n = slen(s);
    if (n <= max) { scopy(buf, s, sizeof(buf)); }
    else { for (int i = 0; i < max - 1; i++) buf[i] = s[i]; buf[max - 1] = '~'; buf[max] = 0; }
    text(x, y, buf, fg, bg);
}

static void set_clip(int x, int y, int w, int h) {
    clip_x0 = imax(x, 0); clip_y0 = imax(y, 0);
    clip_x1 = imin(x + w, scr_w); clip_y1 = imin(y + h, scr_h);
    fb_set_clip(x, y, w, h);
}
static void reset_clip(void) {
    clip_x0 = 0; clip_y0 = 0; clip_x1 = scr_w; clip_y1 = scr_h;
    fb_reset_clip();
}
static int touches_clip(int x, int y, int w, int h) {
    return x < clip_x1 && x + w > clip_x0 && y < clip_y1 && y + h > clip_y0;
}
static int in_rect(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

/* ---------- settings ---------- */

static void derive_colors(void);

static void load_settings(void) {
    settings_file_t f;
    settings_open(&f, "OS/desktop");
    c_bg       = settings_file_color(&f, "desktop_bg_color", 0x2B5E9E);
    c_bar      = settings_file_color(&f, "taskbar_color", 0x1B2230);
    c_bar_text = settings_file_color(&f, "taskbar_text_color", 0xFFFFFF);
    c_accent   = settings_file_color(&f, "accent_color", 0x4A90D9);
    tb_h       = (int)settings_file_int(&f, "taskbar_height", 40, 24, 64);
    show_clock = settings_file_bool(&f, "show_clock", 1);
    show_date  = settings_file_bool(&f, "show_date", 1);
    clock_24h  = settings_file_bool(&f, "clock_24h", 1);
    mouse_set_accel((int)settings_file_int(&f, "mouse_accel", 2, 0, 5));
    arrow_mouse = settings_file_bool(&f, "mouse_keys", 1);
    settings_close(&f);
    settings_open(&f, "OS/system");
    boot_to_desktop = settings_file_bool(&f, "boot_to_desktop", 0);
    settings_close(&f);
    derive_colors();
}

static void derive_colors(void) {
    c_bar_hi   = shade(c_bar, 28);
    c_btn      = shade(c_bar, 20);
    c_menu_bg  = shade(c_bar, 10);
    c_win_bg   = 0xF2F2F2;
    c_win_text = 0x202020;
    c_win_dim  = 0x666666;
    c_title_off      = 0x8A93A3;
    c_title_off_text = 0xEEF0F4;
    c_border   = 0x10151F;
}

/* ---------- time strings ---------- */

static const char *const month_names[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

static void time_string(char *buf, int cap, const rtc_time_t *t) {
    buf[0] = 0;
    if (clock_24h) { scat_2(buf, t->hour, cap); scat(buf, ":", cap); scat_2(buf, t->minute, cap); return; }
    unsigned h = t->hour % 12;
    if (h == 0) h = 12;
    scat_u(buf, h, cap); scat(buf, ":", cap); scat_2(buf, t->minute, cap);
    scat(buf, t->hour >= 12 ? " PM" : " AM", cap);
}

static void date_string(char *buf, int cap, const rtc_time_t *t) {
    buf[0] = 0;
    unsigned m = t->month;
    scat(buf, (m >= 1 && m <= 12) ? month_names[m - 1] : "???", cap);
    scat(buf, " ", cap);
    scat_u(buf, t->day, cap);
}

/* ---------- geometry ---------- */

/* With the 16-pixel font the date goes under the time only if the taskbar is tall enough; otherwise beside it */
static int tray_two_lines(void) { return show_date && tb_h >= 2 * FONT_HEIGHT + 4; }

static int tray_width(void) {
    if (!show_clock) return 0;
    int time_chars = clock_24h ? 5 : 8;
    if (!show_date) return time_chars * FONT_WIDTH + 20;
    if (tray_two_lines()) return (clock_24h ? 6 : 8) * FONT_WIDTH + 20;
    return (6 + 2 + time_chars) * FONT_WIDTH + 20;
}

/* ---- pinned apps: square icon buttons right of the Start button ---- */

static int pin_size(void) { return tb_h - 6; }
static int pins_x0(void) { return 4 + START_W + 8; }
static void pin_rect(int i, int *x, int *y, int *w, int *h) {
    *x = pins_x0() + i * (pin_size() + 4); *y = tb_y + 3; *w = pin_size(); *h = pin_size();
}
static int pins_end(void) {
    int n = pinned_count();
    return n ? pins_x0() + n * (pin_size() + 4) : 4 + START_W + 6;
}

static int find_window_by_owner(int pid) {
    for (int i = 0; i < MAX_WIN; i++) {
        if (!wins[i].used || wins[i].kind != APP_CLIENT) continue;
        gui_app_t *a = gui_app_slot(wins[i].app_slot);
        if (a && a->owner == pid) return i;
    }
    return -1;
}

/* The pinned app that owns this window, or -1 (such windows are reached through their pin, not a task button) */
static int window_pin(int slot) {
    if (wins[slot].kind != APP_CLIENT) return -1;
    gui_app_t *a = gui_app_slot(wins[slot].app_slot);
    if (!a) return -1;
    for (int i = 0; i < pinned_count(); i++) if (pinned_pid(i) == a->owner) return i;
    return -1;
}

typedef struct { int win, x, w; } tbtn_t;

/* Where the task buttons go: one per open window (except windows reached through a pin),
 * in the order the windows were opened */
static int layout_task_buttons(tbtn_t *out) {
    int order[MAX_WIN], n = 0;
    for (int i = 0; i < MAX_WIN; i++) if (wins[i].used && window_pin(i) < 0) order[n++] = i;
    if (!n) return 0;
    int left = pins_end() + 6;
    int right = scr_w - tray_width() - 8;
    int avail = right - left;
    int bw = (avail - (n - 1) * 4) / n;
    if (bw > 160) bw = 160;
    if (bw < 28) bw = 28;
    int x = left;
    for (int k = 0; k < n; k++) {
        out[k].win = order[k]; out[k].x = x; out[k].w = bw;
        x += bw + 4;
    }
    return n;
}

static void add_menu(int id, int pin, const char *label) {
    menu_entry_t *e = &menu[menu_n++];
    e->id = id; e->pin = pin;
    scopy(e->label, label, sizeof(e->label));
}

/* Pinned apps first, then the system windows, then the exit entry */
static void build_menu(void) {
    menu_n = 0;
    for (int i = 0; i < pinned_count(); i++) add_menu(M_APP, i, pinned_get(i)->name);
    if (menu_n) add_menu(M_SEP, -1, "");
    add_menu(M_ABOUT, -1, "About BrackOS");
    add_menu(M_SYSINFO, -1, "System Info");
    add_menu(M_SETTINGS, -1, "Settings");
    add_menu(M_SEP, -1, "");
    add_menu(M_EXIT, -1, "Exit to text shell");
}

static int menu_height(void) {
    int h = 6;
    for (int i = 0; i < menu_n; i++) h += menu[i].id == M_SEP ? MENU_SEP_H : MENU_ITEM_H;
    return h;
}
static int menu_x(void) { return 4; }
static int menu_y(void) { return tb_y - menu_height() - 4; }

/* Index of the menu entry under a point, or -1 (separators never match) */
static int menu_hit(int px, int py) {
    if (!in_rect(px, py, menu_x(), menu_y(), MENU_W, menu_height())) return -1;
    int y = menu_y() + 3;
    for (int i = 0; i < menu_n; i++) {
        int h = menu[i].id == M_SEP ? MENU_SEP_H : MENU_ITEM_H;
        if (menu[i].id != M_SEP && py >= y && py < y + h) return i;
        y += h;
    }
    return -1;
}

static int focus_slot(void) {
    for (int k = znum - 1; k >= 0; k--) if (!wins[zlist[k]].minimized) return zlist[k];
    return -1;
}

/* ---------- window contents ---------- */

static void client_rect(const gwin_t *w, int *x, int *y, int *cw, int *ch) {
    *x = w->x + 1; *y = w->y + TITLE_H + 1; *cw = w->w - 2; *ch = w->h - TITLE_H - 2;
}

static void draw_about(int cx, int cy, int cw, int ch) {
    (void)cw; (void)ch;
    for (int i = 0; "BrackOS"[i]; i++) font_draw_char_scaled(cx + 18 + i * 18, cy + 14, "BrackOS"[i], fbc(c_accent), fbc(c_win_bg), 2, 2);
    char b[64];
    scopy(b, "Version ", sizeof(b)); scat(b, BRACKOS_VERSION, sizeof(b));
    text(cx + 18, cy + 54, b, c_win_text, c_win_bg);
    text(cx + 18, cy + 74, "A small 64-bit hobby operating system.", c_win_dim, c_win_bg);
    fill(cx + 18, cy + 102, cw - 36, 1, 0xC8C8C8);
    text(cx + 18, cy + 114, "Included software", c_win_text, c_win_bg);
    text(cx + 18, cy + 136, "Lua 5.5.1  (MIT license)", c_win_text, c_win_bg);
    text(cx + 18, cy + 154, "Copyright (C) 1994-2026", c_win_dim, c_win_bg);
    text(cx + 18, cy + 172, "Lua.org, PUC-Rio", c_win_dim, c_win_bg);
    text(cx + 18, cy + 194, "Font: DejaVu Sans Mono (see docs)", c_win_dim, c_win_bg);
}

static void row(int cx, int y, const char *label, const char *value) {
    text(cx + 16, y, label, c_win_dim, c_win_bg);
    text(cx + 16 + 11 * FONT_WIDTH, y, value, c_win_text, c_win_bg);
}

static void draw_sysinfo(int cx, int cy, int cw, int ch) {
    (void)cw; (void)ch;
    char b[96];
    int y = cy + 16;
    scopy(b, "BrackOS ", sizeof(b)); scat(b, BRACKOS_VERSION, sizeof(b)); scat(b, " (x86-64)", sizeof(b));
    row(cx, y, "System", b); y += 20;
    b[0] = 0; scat_u(b, (unsigned long)scr_w, sizeof(b)); scat(b, " x ", sizeof(b)); scat_u(b, (unsigned long)scr_h, sizeof(b)); scat(b, ", 32-bit colour", sizeof(b));
    row(cx, y, "Display", b); y += 20;
    uint64_t total_mb = (uint64_t)pmm_total_frames() * 4 / 1024, free_mb = (uint64_t)pmm_free_frame_count() * 4 / 1024;
    b[0] = 0; scat_u(b, (unsigned long)(total_mb - free_mb), sizeof(b)); scat(b, " MB used of ", sizeof(b)); scat_u(b, (unsigned long)total_mb, sizeof(b)); scat(b, " MB", sizeof(b));
    row(cx, y, "Memory", b); y += 20;
    uptime_t up = rtc_get_uptime();
    b[0] = 0;
    if (up.days) { scat_u(b, up.days, sizeof(b)); scat(b, "d ", sizeof(b)); }
    scat_2(b, up.hours, sizeof(b)); scat(b, ":", sizeof(b)); scat_2(b, up.minutes, sizeof(b)); scat(b, ":", sizeof(b)); scat_2(b, up.seconds, sizeof(b));
    row(cx, y, "Uptime", b); y += 20;
    row(cx, y, "Mouse", mouse_get_driver_name()); y += 20;
    row(cx, y, "Disk", kbrkf_mounted() ? "BRKF volume mounted" : "no BRKF volume"); y += 20;
}

/* ---- the Settings window: every desktop setting can be changed here, takes effect at once, and is saved ---- */

static void show_toast(const char *msg);
static void refresh_all_now(void);

enum { ST_BOOL, ST_INT, ST_COLOR };
typedef struct { const char *file, *key, *label; int type; long min, max, step; } sdef_t;
static const sdef_t sdefs[] = {
    { "OS/desktop", "desktop_bg_color",   "Background",      ST_COLOR, 0, 0, 0 },
    { "OS/desktop", "accent_color",       "Accent colour",   ST_COLOR, 0, 0, 0 },
    { "OS/desktop", "taskbar_color",      "Taskbar",         ST_COLOR, 0, 0, 0 },
    { "OS/desktop", "taskbar_text_color", "Taskbar text",    ST_COLOR, 0, 0, 0 },
    { "OS/desktop", "taskbar_height",     "Taskbar height",  ST_INT,  24, 64, 4 },
    { "OS/desktop", "show_clock",         "Show clock",      ST_BOOL,  0, 1, 1 },
    { "OS/desktop", "show_date",          "Show date",       ST_BOOL,  0, 1, 1 },
    { "OS/desktop", "clock_24h",          "24-hour clock",   ST_BOOL,  0, 1, 1 },
    { "OS/system",  "boot_to_desktop",    "Open at startup", ST_BOOL,  0, 1, 1 },
    { "OS/desktop", "mouse_accel",        "Mouse acceleration", ST_INT, 0, 5, 1 },
    { "OS/desktop", "mouse_keys",         "Arrow-key mouse", ST_BOOL,  0, 1, 1 },
};
#define SDEFS ((int)(sizeof(sdefs) / sizeof(sdefs[0])))
static const long sdef_default[SDEFS] = { 0x2B5E9E, 0x4A90D9, 0x1B2230, 0xFFFFFF, 40, 1, 1, 1, 0, 2, 1 };
static const uint32_t palette[] = { 0x2B5E9E, 0x1F7A5C, 0x7A3B8E, 0xA33A4A, 0xC9822B, 0x3A3F4B, 0x0F1B33, 0x1B2230, 0x4A90D9, 0xFFFFFF };
#define PALETTE_N ((int)(sizeof(palette) / sizeof(palette[0])))

#define SET_ROWS_Y 44             /* where the first row starts, below the window's top edge of the drawing area */
#define SET_ROW_H  30
#define TG_W       42             /* on/off switch */
#define TG_H       22
#define SET_X0     190            /* left edge of the controls */
#define SW_W       17             /* palette swatch */
#define SW_STEP    20

static long setting_get(int i) {
    switch (i) {
    case 0: return (long)c_bg;
    case 1: return (long)c_accent;
    case 2: return (long)c_bar;
    case 3: return (long)c_bar_text;
    case 4: return tb_h;
    case 5: return show_clock;
    case 6: return show_date;
    case 7: return clock_24h;
    case 9: return mouse_accel();
    case 10: return arrow_mouse;
    default: return boot_to_desktop;
    }
}

static void setting_put(int i, long v) {
    switch (i) {
    case 0: c_bg = (uint32_t)v; break;
    case 1: c_accent = (uint32_t)v; break;
    case 2: c_bar = (uint32_t)v; break;
    case 3: c_bar_text = (uint32_t)v; break;
    case 4:
        tb_h = (int)v;
        tb_y = scr_h - tb_h;
        for (int k = 0; k < MAX_WIN; k++)                              /* keep windows above the (taller) taskbar */
            if (wins[k].used && wins[k].y > tb_y - TITLE_H - 2) wins[k].y = imax(0, tb_y - TITLE_H - 2);
        break;
    case 5: show_clock = (int)v; break;
    case 6: show_date = (int)v; break;
    case 7: clock_24h = (int)v; break;
    case 9: mouse_set_accel((int)v); break;
    case 10: arrow_mouse = (int)v; if (active) keyboard_mouse_keys(arrow_mouse); break;
    default: boot_to_desktop = (int)v; break;
    }
    derive_colors();
}

/* Change a setting: use it now, and write it to /Settings/OS/desktop.txt */
static void setting_change(int i, long v) {
    if (v == setting_get(i)) return;
    char val[16];
    if (sdefs[i].type == ST_BOOL) { val[0] = v ? 'y' : 'n'; val[1] = 0; }
    else if (sdefs[i].type == ST_INT) { val[0] = 0; scat_u(val, (unsigned long)v, sizeof(val)); }
    else {
        static const char hex[] = "0123456789abcdef";
        for (int k = 0; k < 6; k++) val[k] = hex[(v >> (20 - 4 * k)) & 15];
        val[6] = 0;
    }
    int r = settings_set(sdefs[i].file, sdefs[i].key, val);
    setting_put(i, v);
    refresh_all_now();
    if (r != 0) show_toast("The change could not be saved (kept until you leave the desktop)");
}

static void settings_reset_defaults(void) {
    int failed = 0;
    for (int i = 0; i < SDEFS; i++) {
        if (setting_get(i) == sdef_default[i]) continue;
        char val[16];
        if (sdefs[i].type == ST_BOOL) { val[0] = sdef_default[i] ? 'y' : 'n'; val[1] = 0; }
        else if (sdefs[i].type == ST_INT) { val[0] = 0; scat_u(val, (unsigned long)sdef_default[i], sizeof(val)); }
        else {
            static const char hex[] = "0123456789abcdef";
            for (int k = 0; k < 6; k++) val[k] = hex[(sdef_default[i] >> (20 - 4 * k)) & 15];
            val[6] = 0;
        }
        if (settings_set(sdefs[i].file, sdefs[i].key, val) != 0) failed = 1;
        setting_put(i, sdef_default[i]);
    }
    refresh_all_now();
    if (failed) show_toast("The defaults could not be saved (kept until you leave the desktop)");
}

/* Control rectangles, relative to the window's drawing area */
static void ctl_bool(int row, int *x, int *y, int *w, int *h) { *x = SET_X0; *y = SET_ROWS_Y + row * SET_ROW_H + 4; *w = TG_W; *h = TG_H; }
static void ctl_minus(int row, int *x, int *y, int *w, int *h) { *x = SET_X0; *y = SET_ROWS_Y + row * SET_ROW_H + 4; *w = 22; *h = 22; }
static void ctl_plus(int row, int *x, int *y, int *w, int *h) { *x = SET_X0 + 22 + 8 + 4 * FONT_WIDTH + 8; *y = SET_ROWS_Y + row * SET_ROW_H + 4; *w = 22; *h = 22; }
static void ctl_swatch(int row, int k, int *x, int *y, int *w, int *h) { *x = SET_X0 + k * SW_STEP; *y = SET_ROWS_Y + row * SET_ROW_H + 4; *w = SW_W; *h = 22; }
static void ctl_reset(int *x, int *y, int *w, int *h) { *x = 14; *y = SET_ROWS_Y + SDEFS * SET_ROW_H + 14; *w = 160; *h = 26; }

static void button(int x, int y, int w, int h, const char *label, uint32_t bg, uint32_t fg) {
    fill(x, y, w, h, bg);
    text(x + (w - slen(label) * FONT_WIDTH) / 2, y + (h - FONT_HEIGHT) / 2, label, fg, bg);
}

/* A filled pill: the two ends are half circles of diameter h (w == h gives a circle) */
static void pill(int x, int y, int w, int h, uint32_t rgb) {
    for (int j = 0; j < h; j++) {
        int dy = 2 * j + 1 - h, inset = 0;
        while (inset < h / 2) {
            int dx = 2 * inset + 1 - h;
            if (dx * dx + dy * dy <= h * h) break;
            inset++;
        }
        fill(x + inset, y + j, w - 2 * inset, 1, rgb);
    }
}

/* An on/off switch: a rounded track in the accent colour when on, a white knob that sits right (on) or left (off) */
static void draw_toggle(int x, int y, int on) {
    uint32_t track = on ? c_accent : 0xB4BAC6;
    pill(x - 1, y - 1, TG_W + 2, TG_H + 2, on ? shade(c_accent, -50) : 0x8A92A2);       /* outline */
    pill(x, y, TG_W, TG_H, track);
    int d = TG_H - 6;
    int kx = on ? x + TG_W - d - 3 : x + 3;
    pill(kx, y + 4, d, d, shade(track, -55));                                           /* soft shadow */
    pill(kx, y + 3, d, d, 0xFFFFFF);                                                    /* knob */
    pill(kx + 3, y + 5, d - 6, d - 6, on ? shade(c_accent, 70) : 0xE6E8EE);             /* inner highlight */
}

static void draw_settings(int cx, int cy, int cw, int ch) {
    (void)ch;
    text(cx + 14, cy + 12, "Desktop settings", c_win_text, c_win_bg);
    fill(cx + 14, cy + 34, cw - 28, 1, 0xC8C8C8);
    for (int i = 0; i < SDEFS; i++) {
        int ry = cy + SET_ROWS_Y + i * SET_ROW_H;
        text(cx + 16, ry + (SET_ROW_H - FONT_HEIGHT) / 2, sdefs[i].label, c_win_text, c_win_bg);
        if (i + 1 < SDEFS) fill(cx + 14, ry + SET_ROW_H - 1, cw - 28, 1, 0xE2E4E8);
        int x, y, w, h;
        long v = setting_get(i);
        if (sdefs[i].type == ST_BOOL) {
            ctl_bool(i, &x, &y, &w, &h);
            draw_toggle(cx + x, cy + y, v != 0);
            text(cx + x + w + 12, cy + y + (h - FONT_HEIGHT) / 2, v ? "On" : "Off", v ? c_win_text : c_win_dim, c_win_bg);
        } else if (sdefs[i].type == ST_INT) {
            char num[16]; num[0] = 0; scat_u(num, (unsigned long)v, sizeof(num));
            ctl_minus(i, &x, &y, &w, &h);
            button(cx + x, cy + y, w, h, "-", 0xD4D8E0, c_win_text);
            text(cx + x + 22 + 8, cy + y + (h - FONT_HEIGHT) / 2, num, c_win_text, c_win_bg);
            ctl_plus(i, &x, &y, &w, &h);
            button(cx + x, cy + y, w, h, "+", 0xD4D8E0, c_win_text);
        } else {
            for (int k = 0; k < PALETTE_N; k++) {
                ctl_swatch(i, k, &x, &y, &w, &h);
                if ((long)palette[k] == v) { fill(cx + x - 3, cy + y - 3, w + 6, h + 6, 0x202020); fill(cx + x - 2, cy + y - 2, w + 4, h + 4, 0xFFFFFF); }   /* the colour in use */
                fill(cx + x, cy + y, w, h, palette[k]);
            }
        }
    }
    int x, y, w, h;
    ctl_reset(&x, &y, &w, &h);
    fill(cx + 14, cy + y - 8, cw - 28, 1, 0xC8C8C8);
    button(cx + x, cy + y, w, h, "Reset to defaults", 0xD4D8E0, c_win_text);
    text(cx + 14, cy + y + h + 12, "Changes are saved in /Settings/OS (plain text files)", c_win_dim, c_win_bg);
    text(cx + 14, cy + y + h + 30, "(you can also edit that file by hand)", c_win_dim, c_win_bg);
}

/* A click inside the Settings window; (px, py) are relative to its drawing area */
static void settings_press(int px, int py) {
    for (int i = 0; i < SDEFS; i++) {
        int x, y, w, h;
        long v = setting_get(i);
        if (sdefs[i].type == ST_BOOL) {
            ctl_bool(i, &x, &y, &w, &h);
            if (in_rect(px, py, x, y, w + 48, h)) { setting_change(i, !v); return; }      /* the switch and its On/Off text */
        } else if (sdefs[i].type == ST_INT) {
            ctl_minus(i, &x, &y, &w, &h);
            if (in_rect(px, py, x, y, w, h)) { setting_change(i, v - sdefs[i].step < sdefs[i].min ? sdefs[i].min : v - sdefs[i].step); return; }
            ctl_plus(i, &x, &y, &w, &h);
            if (in_rect(px, py, x, y, w, h)) { setting_change(i, v + sdefs[i].step > sdefs[i].max ? sdefs[i].max : v + sdefs[i].step); return; }
        } else {
            for (int k = 0; k < PALETTE_N; k++) {
                ctl_swatch(i, k, &x, &y, &w, &h);
                if (in_rect(px, py, x - 1, y, w + 3, h)) { setting_change(i, (long)palette[k]); return; }
            }
        }
    }
    int x, y, w, h;
    ctl_reset(&x, &y, &w, &h);
    if (in_rect(px, py, x, y, w, h)) settings_reset_defaults();
}

/* The picture a program drew. Programs use 0x00RRGGBB; convert if the screen is laid out differently. */
static void draw_app_content(const gwin_t *w, int cx, int cy, int cw, int ch) {
    gui_app_t *a = gui_app_slot(w->app_slot);
    if (!a || !a->pixels) { fill(cx, cy, cw, ch, c_win_bg); return; }
    if (fb.bpp == 32 && fb.red_pos == 16 && fb.green_pos == 8 && fb.blue_pos == 0) {
        fb_blit(cx, cy, a->pixels, a->w, a->h, a->w);
        return;
    }
    static uint32_t row[2048];
    int rw = a->w < 2048 ? a->w : 2048;
    for (int y = 0; y < a->h; y++) {
        if (cy + y < clip_y0 || cy + y >= clip_y1) continue;
        const uint32_t *src = a->pixels + (size_t)y * (size_t)a->w;
        for (int x = 0; x < rw; x++) row[x] = fb_make_color((uint8_t)(src[x] >> 16), (uint8_t)(src[x] >> 8), (uint8_t)src[x]);
        fb_blit(cx, cy + y, row, rw, 1, rw);
    }
}

static void draw_content(const gwin_t *w) {
    int cx, cy, cw, ch;
    client_rect(w, &cx, &cy, &cw, &ch);
    if (w->kind == APP_CLIENT) { draw_app_content(w, cx, cy, cw, ch); return; }
    fill(cx, cy, cw, ch, c_win_bg);
    switch (w->kind) {
    case APP_ABOUT:    draw_about(cx, cy, cw, ch); break;
    case APP_SYSINFO:  draw_sysinfo(cx, cy, cw, ch); break;
    case APP_SETTINGS: draw_settings(cx, cy, cw, ch); break;
    case APP_CLIENT:   break;
    }
}

/* ---------- drawing ---------- */

static void draw_window(int slot, int focused) {
    const gwin_t *w = &wins[slot];
    uint32_t tbg = focused ? c_accent : c_title_off;
    uint32_t tfg = focused ? 0xFFFFFF : c_title_off_text;

    fill(w->x, w->y, w->w, w->h, c_border);                          /* 1 px frame */
    fill(w->x + 1, w->y + 1, w->w - 2, TITLE_H, tbg);
    int max_chars = (w->w - 12 - 2 * BTN_SZ - 10) / FONT_WIDTH;
    text_fit(w->x + 8, w->y + 1 + (TITLE_H - FONT_HEIGHT) / 2, w->title, max_chars, tfg, tbg);

    uint32_t btn = shade(tbg, focused ? 22 : 14);
    int by = w->y + 1 + (TITLE_H - BTN_SZ) / 2;
    int close_x = w->x + w->w - 1 - 4 - BTN_SZ;
    int min_x = close_x - 3 - BTN_SZ;
    fill(close_x, by, BTN_SZ, BTN_SZ, btn);
    fill(min_x, by, BTN_SZ, BTN_SZ, btn);
    uint32_t gl = fbc(0xFFFFFF);
    fb_draw_line(close_x + 4, by + 4, close_x + BTN_SZ - 5, by + BTN_SZ - 5, gl);
    fb_draw_line(close_x + 5, by + 4, close_x + BTN_SZ - 4, by + BTN_SZ - 5, gl);
    fb_draw_line(close_x + 4, by + BTN_SZ - 5, close_x + BTN_SZ - 5, by + 4, gl);
    fb_draw_line(close_x + 5, by + BTN_SZ - 5, close_x + BTN_SZ - 4, by + 4, gl);
    fill(min_x + 4, by + BTN_SZ - 6, BTN_SZ - 8, 2, 0xFFFFFF);

    draw_content(w);
}

static void draw_taskbar(void) {
    fill(0, tb_y, scr_w, tb_h, c_bar);
    fill(0, tb_y, scr_w, 1, c_bar_hi);

    /* Start button */
    int sy = tb_y + 3, sh = tb_h - 6;
    uint32_t sbg = menu_open ? shade(c_accent, -30) : (hover_kind == 1 ? shade(c_accent, 22) : c_accent);
    fill(4, sy, START_W, sh, sbg);
    text_bold(4 + (START_W - 7 * FONT_WIDTH) / 2, sy + (sh - FONT_HEIGHT) / 2, "BrackOS", 0xFFFFFF, sbg);

    int fs = focus_slot();

    /* Pinned apps: icon buttons; a bar under the icon while the program runs */
    for (int i = 0; i < pinned_count(); i++) {
        int px, py, pw, ph;
        pin_rect(i, &px, &py, &pw, &ph);
        int pid = pinned_pid(i);
        int win = pid ? find_window_by_owner(pid) : -1;
        uint32_t pbg = (win >= 0 && win == fs) ? shade(c_accent, -20) : ((hover_kind == 2 && hover_idx == i) ? shade(c_btn, 18) : c_btn);
        fill(px, py, pw, ph, pbg);
        const pin_t *pin = pinned_get(i);
        icon_draw(pin->icon, pin->name, px + 3, py + 3, pw - 6, c_accent);
        if (pid) fill(px + 3, tb_y + tb_h - 3, pw - 6, 2, c_accent);
    }

    /* Task buttons */
    tbtn_t tb[MAX_WIN];
    int n = layout_task_buttons(tb);
    for (int k = 0; k < n; k++) {
        const gwin_t *w = &wins[tb[k].win];
        int on = (tb[k].win == fs);
        uint32_t bg = on ? shade(c_accent, -20) : ((hover_kind == 3 && hover_idx == tb[k].win) ? shade(c_btn, 18) : c_btn);
        fill(tb[k].x, sy, tb[k].w, sh, bg);
        if (on) fill(tb[k].x, tb_y + tb_h - 3, tb[k].w, 2, c_accent);
        uint32_t fg = w->minimized ? shade(c_bar_text, -90) : c_bar_text;
        text_fit(tb[k].x + 6, sy + (sh - FONT_HEIGHT) / 2, w->title, (tb[k].w - 12) / FONT_WIDTH, fg, bg);
    }

    /* Clock and date */
    if (show_clock) {
        rtc_time_t now = rtc_get_time();
        char t[24], d[24];
        time_string(t, sizeof(t), &now);
        int tw = tray_width(), tx = scr_w - tw - 4;
        if (tray_two_lines()) {
            date_string(d, sizeof(d), &now);
            int y1 = tb_y + (tb_h - 2 * FONT_HEIGHT) / 2;
            text(tx + (tw - slen(t) * FONT_WIDTH) / 2, y1, t, c_bar_text, c_bar);
            text(tx + (tw - slen(d) * FONT_WIDTH) / 2, y1 + FONT_HEIGHT, d, shade(c_bar_text, -70), c_bar);
        } else if (show_date) {
            date_string(d, sizeof(d), &now);
            scat(d, "  ", sizeof(d)); scat(d, t, sizeof(d));
            text(tx + (tw - slen(d) * FONT_WIDTH) / 2, tb_y + (tb_h - FONT_HEIGHT) / 2, d, c_bar_text, c_bar);
        } else {
            text(tx + (tw - slen(t) * FONT_WIDTH) / 2, tb_y + (tb_h - FONT_HEIGHT) / 2, t, c_bar_text, c_bar);
        }
    }
}

static void draw_menu(void) {
    int x = menu_x(), y = menu_y(), h = menu_height();
    fill(x - 1, y - 1, MENU_W + 2, h + 2, c_border);
    fill(x, y, MENU_W, h, c_menu_bg);
    int iy = y + 3;
    for (int i = 0; i < menu_n; i++) {
        if (menu[i].id == M_SEP) {
            fill(x + 8, iy + MENU_SEP_H / 2, MENU_W - 16, 1, c_bar_hi);
            iy += MENU_SEP_H;
            continue;
        }
        uint32_t bg = (i == menu_hot) ? c_accent : c_menu_bg;
        fill(x + 3, iy, MENU_W - 6, MENU_ITEM_H, bg);
        int tx = x + 16;
        if (menu[i].id == M_APP) {
            const pin_t *pin = pinned_get(menu[i].pin);
            icon_draw(pin->icon, pin->name, x + 10, iy + (MENU_ITEM_H - 20) / 2, 20, c_accent);
            tx = x + 40;
        }
        text(tx, iy + (MENU_ITEM_H - FONT_HEIGHT) / 2, menu[i].label, 0xFFFFFF, bg);
        iy += MENU_ITEM_H;
    }
}

#define TOAST_H 28

static void refresh(int x, int y, int w, int h);

static void draw_toast(void) {
    if (!toast_until) return;
    int w = slen(toast_text) * FONT_WIDTH + 30;
    if (w > scr_w - 20) w = scr_w - 20;
    int x = (scr_w - w) / 2, y = tb_y - TOAST_H - 14;
    fill(x - 1, y - 1, w + 2, TOAST_H + 2, c_border);
    fill(x, y, w, TOAST_H, c_menu_bg);
    fill(x, y, 5, TOAST_H, c_accent);
    text_fit(x + 16, y + (TOAST_H - FONT_HEIGHT) / 2, toast_text, (w - 24) / FONT_WIDTH, 0xFFFFFF, c_menu_bg);
}

static void show_toast(const char *msg) {
    scopy(toast_text, msg, sizeof(toast_text));
    toast_until = timer_get_ticks() + 450;                                  /* about 4.5 seconds */
    refresh(0, tb_y - TOAST_H - 16, scr_w, TOAST_H + 16);
}

/* The name of what the pointer is over on the taskbar, in a small box above it */
static void draw_tooltip(void) {
    if (hover_kind < 2) return;
    const char *label = 0;
    int bx = 0, bw = 0;
    if (hover_kind == 2) {
        const pin_t *pin = pinned_get(hover_idx);
        if (!pin) return;
        label = pin->name;
        int py, ph; pin_rect(hover_idx, &bx, &py, &bw, &ph);
    } else {
        tbtn_t tb[MAX_WIN];
        int n = layout_task_buttons(tb);
        for (int k = 0; k < n; k++) if (tb[k].win == hover_idx) { bx = tb[k].x; bw = tb[k].w; label = wins[tb[k].win].title; }
        if (!label || slen(label) <= (bw - 12) / FONT_WIDTH) return;           /* only when the button cut the title short */
    }
    int w = slen(label) * FONT_WIDTH + 16, y = tb_y - 28;
    int x = bx + (bw - w) / 2;
    if (x + w > scr_w - 4) x = scr_w - 4 - w;
    if (x < 4) x = 4;
    fill(x - 1, y - 1, w + 2, 24, c_border);
    fill(x, y, w, 22, c_menu_bg);
    text(x + 8, y + (22 - FONT_HEIGHT) / 2, label, 0xFFFFFF, c_menu_bg);
}

static void draw_scene(void) {
    fill(0, 0, scr_w, scr_h, c_bg);
    int fs = focus_slot();
    for (int k = 0; k < znum; k++) {
        const gwin_t *w = &wins[zlist[k]];
        if (w->minimized) continue;
        if (touches_clip(w->x, w->y, w->w, w->h)) draw_window(zlist[k], zlist[k] == fs);
    }
    if (touches_clip(0, tb_y, scr_w, tb_h)) draw_taskbar();
    if (touches_clip(0, tb_y - 30, scr_w, 30)) draw_tooltip();
    if (menu_open && touches_clip(menu_x() - 1, menu_y() - 1, MENU_W + 2, menu_height() + 2)) draw_menu();
    if (toast_until && touches_clip(0, tb_y - TOAST_H - 16, scr_w, TOAST_H + 16)) draw_toast();
}

/* Redraw one region of the screen, keeping the pointer on top */
static void refresh(int x, int y, int w, int h) {
    if (!active) return;
    int x1 = imin(x + w, scr_w), y1 = imin(y + h, scr_h);
    x = imax(x, 0); y = imax(y, 0);
    if (x >= x1 || y >= y1) return;
    cursor_hide();
    set_clip(x, y, x1 - x, y1 - y);
    draw_scene();
    reset_clip();
    fb_present();
    cursor_forget();
    cursor_draw(cur_x, cur_y);
}

#define TASKBAR_BAND 52
static void refresh_taskbar(void) { refresh(0, tb_y - TASKBAR_BAND, scr_w, tb_h + TASKBAR_BAND); }
static void refresh_all_now(void) { refresh(0, 0, scr_w, scr_h); }
static void refresh_menu_area(void) { refresh(menu_x() - 1, menu_y() - 1, MENU_W + 2, menu_height() + 2); }
static void refresh_window(int slot) { refresh(wins[slot].x, wins[slot].y, wins[slot].w, wins[slot].h); }

void desktop_redraw_all(void) { refresh(0, 0, scr_w, scr_h); }

/* ---------- windows ---------- */

static void raise_window(int slot) {
    int k = 0;
    while (k < znum && zlist[k] != slot) k++;
    if (k == znum) return;
    for (; k < znum - 1; k++) zlist[k] = zlist[k + 1];
    zlist[znum - 1] = slot;
}

static void open_app(app_t kind) {
    for (int i = 0; i < MAX_WIN; i++) {
        if (wins[i].used && wins[i].kind == kind) {         /* already open: bring it back */
            wins[i].minimized = 0;
            raise_window(i);
            refresh_window(i);
            refresh_taskbar();
            return;
        }
    }
    int slot = -1;
    for (int i = 0; i < MAX_WIN; i++) if (!wins[i].used) { slot = i; break; }
    if (slot < 0) return;

    gwin_t *w = &wins[slot];
    w->used = 1; w->kind = kind; w->minimized = 0; w->app_slot = -1; w->close_deadline = 0;
    switch (kind) {
    case APP_ABOUT:    w->w = 340; w->h = 262; scopy(w->title, "About BrackOS", sizeof(w->title)); break;
    case APP_SYSINFO:  w->w = 420; w->h = 192; scopy(w->title, "System Info", sizeof(w->title)); break;
    case APP_SETTINGS: w->w = 470; w->h = TITLE_H + 2 + SET_ROWS_Y + SDEFS * SET_ROW_H + 110; scopy(w->title, "Settings", sizeof(w->title)); break;
    case APP_CLIENT:   return;                       /* program windows are created by adopt_app_window() */
    }
    int n = 0;
    for (int i = 0; i < MAX_WIN; i++) if (wins[i].used && i != slot) n++;
    w->x = 70 + 26 * n; w->y = 40 + 26 * n;
    if (w->x + w->w > scr_w - 4) w->x = imax(0, scr_w - 4 - w->w);
    if (w->y + w->h > tb_y - 4) w->y = imax(0, tb_y - 4 - w->h);
    zlist[znum++] = slot;
    refresh_window(slot);
    refresh_taskbar();
}

static void close_window(int slot) {
    gwin_t old = wins[slot];
    wins[slot].used = 0;
    int k = 0;
    while (k < znum && zlist[k] != slot) k++;
    for (; k < znum - 1; k++) zlist[k] = zlist[k + 1];
    if (znum) znum--;
    if (drag_win == slot) drag_win = -1;
    refresh(old.x, old.y, old.w, old.h);
    refresh_taskbar();
}

static void minimize_window(int slot) {
    wins[slot].minimized = 1;
    refresh_window(slot);
    refresh_taskbar();
}

static void close_menu(void) {
    if (!menu_open) return;
    menu_open = 0; menu_hot = -1;
    refresh_menu_area();
    refresh_taskbar();
}

static void open_menu(void) {
    menu_open = 1; menu_hot = -1; hover_kind = 0;
    refresh_menu_area();
    refresh_taskbar();
}

static void activate_pin(int i);

static void activate_menu(int idx) {
    int id = menu[idx].id, pin = menu[idx].pin;
    menu_open = 0; menu_hot = -1;
    refresh_menu_area();
    refresh_taskbar();
    if (id == M_EXIT) want_exit = 1;
    else if (id == M_ABOUT) open_app(APP_ABOUT);
    else if (id == M_SYSINFO) open_app(APP_SYSINFO);
    else if (id == M_SETTINGS) open_app(APP_SETTINGS);
    else if (id == M_APP) activate_pin(pin);
}

/* ---------- windows of programs ---------- */

static void toggle_window(int slot) {                    /* what a task button or a pin does to its window */
    if (wins[slot].minimized) { wins[slot].minimized = 0; raise_window(slot); }
    else if (slot == focus_slot()) wins[slot].minimized = 1;
    else raise_window(slot);
    refresh_window(slot);
    refresh_taskbar();
}

/* What is under a point on the taskbar: Start (1), a pinned app (2, idx = pin), a task button (3, idx = window) */
static int taskbar_hit(int x, int y, int *kind, int *idx) {
    if (y < tb_y) return 0;
    if (in_rect(x, y, 4, tb_y + 3, START_W, tb_h - 6)) { *kind = 1; *idx = 0; return 1; }
    for (int i = 0; i < pinned_count(); i++) {
        int px, py, pw, ph;
        pin_rect(i, &px, &py, &pw, &ph);
        if (in_rect(x, y, px, py, pw, ph)) { *kind = 2; *idx = i; return 1; }
    }
    tbtn_t tb[MAX_WIN];
    int n = layout_task_buttons(tb);
    for (int k = 0; k < n; k++)
        if (in_rect(x, y, tb[k].x, tb_y + 3, tb[k].w, tb_h - 6)) { *kind = 3; *idx = tb[k].win; return 1; }
    return 0;
}

static void update_hover(int x, int y) {
    int kind = 0, idx = 0;
    if (!menu_open) taskbar_hit(x, y, &kind, &idx);
    if (kind != hover_kind || idx != hover_idx) { hover_kind = kind; hover_idx = idx; refresh_taskbar(); }
}

static void launch_pin(int i) {
    const pin_t *pin = pinned_get(i);
    int pid = pinned_launch(i);
    if (pid <= 0) {                                                   /* say why nothing happened */
        char msg[100];
        scopy(msg, "Could not start ", sizeof(msg)); scat(msg, pin->name, sizeof(msg));
        if (pid == -2) scat(msg, ": program not found", sizeof(msg));
        else if (pid == -8) scat(msg, ": not a valid program", sizeof(msg));
        else if (pid == -12) scat(msg, ": out of memory", sizeof(msg));
        else { scat(msg, ": error ", sizeof(msg)); scat_u(msg, (unsigned long)(pid < 0 ? -pid : pid), sizeof(msg)); }
        show_toast(msg);
        return;
    }
    pin_had_window[i] = 0;
    refresh_taskbar();
}

/* A click on a pinned app: start it, or show, hide or focus its window */
static void activate_pin(int i) {
    int pid = pinned_pid(i);
    if (!pid) { launch_pin(i); return; }
    int slot = find_window_by_owner(pid);
    if (slot >= 0) toggle_window(slot);
}

static void client_origin(const gwin_t *w, int *cx, int *cy) { *cx = w->x + 1; *cy = w->y + TITLE_H + 1; }

static void post_to_window(int slot, int type, int key, int x, int y, int buttons, int extra) {
    gwin_t *w = &wins[slot];
    if (!w->used || w->kind != APP_CLIENT) return;
    gui_event_t ev = { type, key, x, y, buttons, extra };
    gui_app_post(w->app_slot, &ev);
}

static void post_mouse(int slot, int type, int x, int y, int buttons) {
    int cx, cy;
    client_origin(&wins[slot], &cx, &cy);
    post_to_window(slot, type, 0, x - cx, y - cy, buttons, 0);
}

/* The window's program gets 3 seconds to react to the close button (it receives a CLOSE event); a second
 * click, or running out of time, ends the program. */
static void request_app_close(int slot) {
    gwin_t *w = &wins[slot];
    uint64_t now = timer_get_ticks();
    if (w->close_deadline) {
        gui_app_t *a = gui_app_slot(w->app_slot);
        if (a) sched_kill(a->owner);
        gui_app_mark_closing(w->app_slot);
        return;
    }
    w->close_deadline = now + 300;
    post_to_window(slot, GUI_EV_CLOSE, 0, 0, 0, 0, 0);
}

static int app_window_for_slot(int app_slot) {
    for (int i = 0; i < MAX_WIN; i++) if (wins[i].used && wins[i].kind == APP_CLIENT && wins[i].app_slot == app_slot) return i;
    return -1;
}

/* A program asked for a window: give it one, on top, with the focus */
static void adopt_app_window(int app_slot) {
    gui_app_t *a = gui_app_slot(app_slot);
    int slot = -1;
    for (int i = 0; i < MAX_WIN; i++) if (!wins[i].used) { slot = i; break; }
    if (slot < 0) { gui_app_mark_closing(app_slot); return; }          /* no room: the program's calls start failing */

    gwin_t *w = &wins[slot];
    w->used = 1; w->kind = APP_CLIENT; w->minimized = 0; w->app_slot = app_slot; w->close_deadline = 0;
    w->w = a->w + 2; w->h = a->h + TITLE_H + 2;
    scopy(w->title, a->title[0] ? a->title : "Program", sizeof(w->title));
    int n = 0;
    for (int i = 0; i < MAX_WIN; i++) if (wins[i].used && i != slot) n++;
    w->x = 90 + 26 * n; w->y = 30 + 26 * n;
    if (w->x + w->w > scr_w - 4) w->x = imax(0, scr_w - 4 - w->w);
    if (w->y + w->h > tb_y - 4) w->y = imax(0, tb_y - 4 - w->h);
    for (int i = 0; i < pinned_count(); i++) if (pinned_pid(i) == a->owner) pin_had_window[i] = 1;
    zlist[znum++] = slot;
    gui_app_adopt(app_slot);
    refresh_window(slot);
    refresh_taskbar();
}

static void remove_app_window(int slot) {
    gwin_t old = wins[slot];
    wins[slot].used = 0;
    int k = 0;
    while (k < znum && zlist[k] != slot) k++;
    for (; k < znum - 1; k++) zlist[k] = zlist[k + 1];
    if (znum) znum--;
    if (drag_win == slot) drag_win = -1;
    if (app_capture == slot) app_capture = -1;
    refresh(old.x, old.y, old.w, old.h);
    refresh_taskbar();
}

static void repaint_focus_change(int before);

/* Called every timer tick: take over new windows, redraw changed ones, remove closed ones */
static void sync_apps(void) {
    uint64_t now = timer_get_ticks();
    for (int as = 0; as < GUI_MAX_APPS; as++) {
        gui_app_t *a = gui_app_slot(as);
        int state = a->state;
        if (state == GUI_SLOT_FREE) continue;
        int w = app_window_for_slot(as);

        if (state == GUI_SLOT_NEW && w < 0) {
            int before = focus_slot();
            adopt_app_window(as);
            repaint_focus_change(before);
            state = a->state;
        }
        if (state != GUI_SLOT_CLOSING) {                                  /* did the program exit? */
            task_t *t = task_by_pid(a->owner);
            if (!t || t->state == TASK_ZOMBIE) { gui_app_mark_closing(as); state = GUI_SLOT_CLOSING; }
        }
        if (state == GUI_SLOT_CLOSING) {
            if (w >= 0) {
                int before = focus_slot();
                remove_app_window(w);
                repaint_focus_change(before);
            }
            gui_app_reap(as);                                             /* retried next tick if a system call is still using it */
            continue;
        }
        if (w < 0) continue;

        gwin_t *win = &wins[w];
        gui_rect_t r;
        if (gui_app_take_dirty(as, &r) && !win->minimized) {
            int cx, cy;
            client_origin(win, &cx, &cy);
            refresh(cx + r.x, cy + r.y, r.w, r.h);
        }
        char title[GUI_TITLE_MAX];
        if (gui_app_take_title(as, title, sizeof(title))) {
            scopy(win->title, title, sizeof(win->title));
            refresh(win->x, win->y, win->w, TITLE_H + 2);
            refresh_taskbar();
        }
        if (win->close_deadline && now >= win->close_deadline) {          /* it ignored the close button */
            sched_kill(a->owner);
            gui_app_mark_closing(as);
        }
    }
}

/* ---------- mouse ---------- */

static void on_press(int x, int y) {
    if (menu_open) {
        int idx = menu_hit(x, y);
        if (idx >= 0) { activate_menu(idx); return; }
        if (in_rect(x, y, 4, tb_y + 3, START_W, tb_h - 6)) { close_menu(); return; }   /* Start again closes it */
        close_menu();                                                                   /* any other click only closes the menu */
        return;
    }

    if (y >= tb_y) {                                                                    /* taskbar */
        int kind = 0, idx = 0;
        if (!taskbar_hit(x, y, &kind, &idx)) return;
        if (kind == 1) open_menu();
        else if (kind == 2) activate_pin(idx);
        else toggle_window(idx);
        return;
    }

    for (int k = znum - 1; k >= 0; k--) {                                               /* windows, top first */
        int slot = zlist[k];
        gwin_t *w = &wins[slot];
        if (w->minimized || !in_rect(x, y, w->x, w->y, w->w, w->h)) continue;

        int by = w->y + 1 + (TITLE_H - BTN_SZ) / 2;
        int close_x = w->x + w->w - 1 - 4 - BTN_SZ;
        int min_x = close_x - 3 - BTN_SZ;
        if (in_rect(x, y, close_x, by, BTN_SZ, BTN_SZ)) {
            if (w->kind == APP_CLIENT) request_app_close(slot); else close_window(slot);
            return;
        }
        if (in_rect(x, y, min_x, by, BTN_SZ, BTN_SZ)) { minimize_window(slot); return; }

        if (slot != focus_slot()) { raise_window(slot); refresh_window(slot); refresh_taskbar(); }
        if (y < w->y + 1 + TITLE_H) { drag_win = slot; drag_ox = x - w->x; drag_oy = y - w->y; }
        else if (w->kind == APP_SETTINGS) settings_press(x - (w->x + 1), y - (w->y + TITLE_H + 1));
        else if (w->kind == APP_CLIENT) { app_capture = slot; post_mouse(slot, GUI_EV_MOUSE_DOWN, x, y, MOUSE_BTN_LEFT); }
        return;
    }
}

static void on_move(int x, int y, int buttons) {
    if (drag_win < 0 && app_capture < 0) update_hover(x, y);
    if (drag_win >= 0) {
        if (!(buttons & MOUSE_BTN_LEFT)) { drag_win = -1; return; }     /* the release was missed */
        gwin_t *w = &wins[drag_win];
        int nx = x - drag_ox, ny = y - drag_oy;
        if (nx < 40 - w->w) nx = 40 - w->w;                             /* keep a grip of the title bar on screen */
        if (nx > scr_w - 40) nx = scr_w - 40;
        if (ny < 0) ny = 0;
        if (ny > tb_y - TITLE_H - 2) ny = tb_y - TITLE_H - 2;
        if (nx == w->x && ny == w->y) return;
        int ox = w->x, oy = w->y;
        w->x = nx; w->y = ny;
        int ux = imin(ox, nx), uy = imin(oy, ny);
        int ux1 = imax(ox, nx) + w->w, uy1 = imax(oy, ny) + w->h;
        refresh(ux, uy, ux1 - ux, uy1 - uy);
        return;
    }
    if (app_capture >= 0) {                                                  /* a program has the mouse while its button is down */
        if (wins[app_capture].used) post_mouse(app_capture, GUI_EV_MOUSE_MOVE, x, y, buttons);
        return;
    }
    if (!menu_open && y < tb_y) {                                            /* hovering over a program's window */
        for (int k = znum - 1; k >= 0; k--) {
            int slot = zlist[k];
            gwin_t *w = &wins[slot];
            if (w->minimized || !in_rect(x, y, w->x, w->y, w->w, w->h)) continue;
            if (w->kind == APP_CLIENT && y >= w->y + 1 + TITLE_H) post_mouse(slot, GUI_EV_MOUSE_MOVE, x, y, buttons);
            break;
        }
    }
    if (menu_open) {
        int idx = menu_hit(x, y);
        if (idx != menu_hot) { menu_hot = idx; refresh_menu_area(); }
    }
}

/* ---------- public ---------- */

/* A change of focus recolours two title bars. Whatever redrew part of the screen for the action itself
 * may have covered only a corner of them, so repaint both windows completely. */
static void repaint_focus_change(int before) {
    int after = focus_slot();
    if (after == before) return;
    if (before >= 0 && wins[before].used && wins[before].kind == APP_CLIENT) {
        gui_app_set_focused(wins[before].app_slot, 0);
        post_to_window(before, GUI_EV_FOCUS, 0, 0, 0, 0, 0);
    }
    if (after >= 0 && wins[after].kind == APP_CLIENT) {
        gui_app_set_focused(wins[after].app_slot, 1);
        post_to_window(after, GUI_EV_FOCUS, 0, 0, 0, 0, 1);
    }
    if (before >= 0 && wins[before].used && !wins[before].minimized) refresh_window(before);
    if (after >= 0) refresh_window(after);
    refresh_taskbar();
}

static int handle_event(const input_event_t *ev) {
    switch (ev->type) {
    case INPUT_KEY: {
        int fs = focus_slot();
        if (menu_open) { if (ev->key == 27) close_menu(); }             /* Esc closes the menu first */
        else if (fs >= 0 && wins[fs].kind == APP_CLIENT) post_to_window(fs, GUI_EV_KEY, (unsigned char)ev->key, 0, 0, 0, 0);
        else if (ev->key == 27) {
            if (fs >= 0) close_window(fs);                              /* a system window: Esc closes it */
            else if (znum == 0) want_exit = 1;                          /* nothing open at all: Esc leaves the desktop */
        }
        break;
    }
    case INPUT_MOUSE_MOVE:
        cur_x = ev->x; cur_y = ev->y;
        cursor_update(cur_x, cur_y);
        on_move(ev->x, ev->y, ev->buttons);
        break;
    case INPUT_MOUSE_BUTTON:
        cur_x = ev->x; cur_y = ev->y;
        if (ev->changed & MOUSE_BTN_LEFT) {
            if (ev->buttons & MOUSE_BTN_LEFT) on_press(ev->x, ev->y);
            else {
                drag_win = -1;
                if (app_capture >= 0) {
                    if (wins[app_capture].used) post_mouse(app_capture, GUI_EV_MOUSE_UP, ev->x, ev->y, 0);
                    app_capture = -1;
                }
            }
        }
        break;
    default: break;
    }
    return want_exit;
}

int desktop_handle_event(const input_event_t *ev) {
    if (!active) return 0;
    int before = focus_slot();
    int r = handle_event(ev);
    repaint_focus_change(before);
    return r;
}

void desktop_tick(void) {
    if (!active) return;
    sync_apps();                                                        /* every tick, so a program's picture is on screen within 10 ms */
    uint64_t t = timer_get_ticks();
    if (t < next_check) return;
    next_check = t + 50;                                                /* twice a second is plenty */

    if (toast_until && t >= toast_until) { toast_until = 0; refresh(0, tb_y - TOAST_H - 16, scr_w, TOAST_H + 16); }

    int mask = 0;                                                       /* a pinned program started or finished: show it */
    for (int i = 0; i < pinned_count(); i++) if (pinned_pid(i)) mask |= 1 << i;
    if (mask != last_pin_mask) {
        int old = last_pin_mask;
        last_pin_mask = mask;
        if (old >= 0) {
            refresh_taskbar();
            for (int i = 0; i < pinned_count(); i++) {                  /* one that ended without ever showing a window: say so */
                const pin_t *pin = pinned_get(i);
                if (!(old & (1 << i)) || (mask & (1 << i)) || !pin->exited) continue;
                if (!pin_had_window[i]) {
                    char msg[100];
                    scopy(msg, pin->name, sizeof(msg));
                    if (pin->exit_status & 0x7F) scat(msg, " crashed before opening a window", sizeof(msg));
                    else {
                        int code = (pin->exit_status >> 8) & 255;
                        const char *why = code == 12 ? "out of memory" : code == 19 ? "desktop not ready" : code == 22 ? "bad window size" : code == 24 ? "too many windows" : code == 38 ? "no window support" : 0;
                        scat(msg, " stopped before opening a window (", sizeof(msg));
                        if (why) { scat(msg, why, sizeof(msg)); scat(msg, ", ", sizeof(msg)); }
                        scat(msg, "code ", sizeof(msg)); scat_u(msg, (unsigned long)code, sizeof(msg)); scat(msg, ")", sizeof(msg));
                    }
                    show_toast(msg);
                }
                pinned_ack_exit(i);
            }
        }
    }

    if (show_clock) {
        rtc_time_t now = rtc_get_time();
        if (now.minute != last_minute || now.day != last_day) {
            last_minute = now.minute; last_day = now.day;
            refresh(scr_w - tray_width() - 4, tb_y, tray_width() + 4, tb_h);
        }
    }
    for (int i = 0; i < MAX_WIN; i++) {                                 /* the System Info window shows the uptime */
        if (wins[i].used && wins[i].kind == APP_SYSINFO && !wins[i].minimized) {
            uptime_t up = rtc_get_uptime();
            int s = (int)(up.seconds + 60 * up.minutes);
            if (s != last_uptime_s) { last_uptime_s = s; refresh_window(i); }
        }
    }
}

void desktop_init(void) {
    scr_w = (int)fb.width; scr_h = (int)fb.height;
    load_settings();
    tb_y = scr_h - tb_h;
    for (int i = 0; i < MAX_WIN; i++) { wins[i].used = 0; wins[i].app_slot = -1; wins[i].close_deadline = 0; }
    znum = 0; menu_open = 0; menu_hot = -1; drag_win = -1; app_capture = -1; want_exit = 0;
    toast_until = 0; hover_kind = 0; hover_idx = 0;
    for (int i = 0; i < MAX_PINS; i++) pin_had_window[i] = 0;
    pinned_load();
    build_menu();
    gui_app_set_available(1, scr_w, scr_h);
    last_minute = last_day = last_uptime_s = -1;
    last_pin_mask = -1;
    next_check = 0;
    if (!mouse_irq_active()) { mouse_state.x = scr_w / 2; mouse_state.y = scr_h / 2; }
    cur_x = mouse_get()->x; cur_y = mouse_get()->y;
    reset_clip();
    active = 1;
    cursor_init();
    cursor_forget();
    refresh(0, 0, scr_w, scr_h);
}

void desktop_menu_point(int which, int *x, int *y) {
    *x = menu_x() + 40; *y = 0;
    int iy = menu_y() + 3;
    for (int i = 0; i < menu_n; i++) {
        int h = menu[i].id == M_SEP ? MENU_SEP_H : MENU_ITEM_H;
        int match = (which >= 10) ? (menu[i].id == M_APP && menu[i].pin == which - 10)
                  : (which == 0 && menu[i].id == M_ABOUT) || (which == 1 && menu[i].id == M_SYSINFO) ||
                    (which == 2 && menu[i].id == M_SETTINGS) || (which == 3 && menu[i].id == M_EXIT);
        if (match) { *y = iy + h / 2; return; }
        iy += h;
    }
}
int desktop_settings_point(int kind, int row, int k, int *x, int *y) {     /* kind: 0 bool/minus, 1 plus, 2 swatch k, 3 reset */
    for (int i = 0; i < MAX_WIN; i++) {
        if (!wins[i].used || wins[i].kind != APP_SETTINGS) continue;
        int ox = wins[i].x + 1, oy = wins[i].y + TITLE_H + 1, cx, cy, cw, ch;
        switch (kind) {
        case 0: if (sdefs[row].type == ST_BOOL) ctl_bool(row, &cx, &cy, &cw, &ch); else ctl_minus(row, &cx, &cy, &cw, &ch); break;
        case 1: ctl_plus(row, &cx, &cy, &cw, &ch); break;
        case 2: ctl_swatch(row, k, &cx, &cy, &cw, &ch); break;
        default: ctl_reset(&cx, &cy, &cw, &ch); break;
        }
        *x = ox + cx + cw / 2; *y = oy + cy + ch / 2;
        return 1;
    }
    return 0;
}
int  desktop_toast_active(void) { return toast_until != 0; }
const char *desktop_toast_text(void) { return toast_text; }
int  desktop_task_button_count(void) { tbtn_t tb[MAX_WIN]; return layout_task_buttons(tb); }
int  desktop_window_minimized(int index) { return wins[zlist[index]].minimized; }
int  desktop_pin_count(void) { return pinned_count(); }
void desktop_pin_rect(int i, int *x, int *y, int *w, int *h) { pin_rect(i, x, y, w, h); }
int  desktop_window_count(void) { return znum; }
int  desktop_menu_is_open(void) { return menu_open; }
int  desktop_focused_kind(void) { int s = focus_slot(); return s < 0 ? -1 : (int)wins[s].kind; }
void desktop_window_rect(int index, int *x, int *y, int *w, int *h) {
    const gwin_t *g = &wins[zlist[index]];
    *x = g->x; *y = g->y; *w = g->w; *h = g->h;
}

static void (*saved_idle_hook)(void);

/* Leaving the desktop: programs lose their windows, so end them */
void desktop_shutdown_apps(void) {
    gui_app_set_available(0, 0, 0);                                     /* no new windows from now on */
    for (int i = 0; i < pinned_count(); i++) { int pid = pinned_pid(i); if (pid) sched_kill(pid); }
    for (int as = 0; as < GUI_MAX_APPS; as++) {
        gui_app_t *a = gui_app_slot(as);
        if (a->state == GUI_SLOT_FREE) continue;
        sched_kill(a->owner);
        gui_app_mark_closing(as);
    }
    for (int tries = 0; tries < 5; tries++) {                           /* a system call may still be copying: give it a moment */
        int left = 0;
        for (int as = 0; as < GUI_MAX_APPS; as++) if (gui_app_slot(as)->state != GUI_SLOT_FREE && !gui_app_reap(as)) left++;
        if (!left) break;
        sched_sleep_ticks(1);
    }
}

void desktop_run(void) {
    if (!fb.available) return;
    font_init();
    desktop_init();
    keyboard_mouse_keys(arrow_mouse);
    saved_idle_hook = input_idle_hook;
    input_event_t pending;
    int have_pending = 0;
    for (;;) {
        /* The kernel is not preemptible: a program only runs while this thread is blocked or yielding. So the
         * desktop must never wait with a bare "hlt" (that is what input_wait does). It sleeps for one timer tick
         * at a time instead, which hands the CPU to every program that wants it. */
        keyboard_service();
        if (saved_idle_hook) saved_idle_hook();                  /* whatever else wants to run while we wait (network polling) */
        desktop_tick();
        input_event_t ev;
        if (have_pending) { ev = pending; have_pending = 0; }
        else if (!input_poll(&ev)) { sched_sleep_ticks(1); continue; }
        if (ev.type == INPUT_MOUSE_MOVE) {     /* a fast mouse queues many moves: only the last one matters */
            input_event_t next;
            while (input_poll(&next)) {
                if (next.type == INPUT_MOUSE_MOVE) ev = next;
                else { pending = next; have_pending = 1; break; }
            }
        }
        if (desktop_handle_event(&ev)) break;
        sched_yield();                         /* drawing took a while: let the programs have their turn */
    }
    active = 0;
    keyboard_mouse_keys(0);
    desktop_shutdown_apps();
    cursor_hide();
    input_idle_hook = saved_idle_hook;
}
