#include "icons.h"
#include "fb.h"
#include "font.h"

static uint32_t C(uint32_t rgb) { return fb_make_color((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb); }
static void box(int x, int y, int w, int h, uint32_t rgb) { fb_fill_rect(x, y, w, h, C(rgb)); }
static int at_least(int v, int lo) { return v < lo ? lo : v; }

/* All sizes are fractions of the icon size, so the icons scale with the taskbar height */

static void icon_pong(int x, int y, int s) {
    box(x, y, s, s, 0x10151F);                                         /* dark court */
    box(x + 1, y + 1, s - 2, s - 2, 0x1C2A44);
    int dash = at_least(s / 12, 1);
    for (int i = 1; i < s - 2; i += dash * 3) box(x + s / 2 - dash / 2, y + i, dash, dash * 2, 0x6F83A8);   /* centre line */
    int pw = at_least(s / 9, 2), ph = at_least(s * 2 / 5, 4);
    box(x + s / 7, y + s / 6, pw, ph, 0xFFFFFF);                       /* left paddle */
    box(x + s - s / 7 - pw, y + s / 2, pw, ph, 0xFFFFFF);              /* right paddle */
    int b = at_least(s / 7, 2);
    box(x + s * 5 / 8, y + s / 4, b, b, 0xFFD34E);                     /* ball */
}

static void icon_calculator(int x, int y, int s) {
    int bx = x + s / 8, bw = s - s / 4;
    box(bx, y, bw, s, 0x10151F);                                       /* body with a dark edge */
    box(bx + 1, y + 1, bw - 2, s - 2, 0xD7DCE4);
    int dx = bx + 3, dw = bw - 6, dh = at_least(s / 5, 3);
    box(dx, y + 3, dw, dh, 0x2F7D58);                                  /* display */
    int k = at_least(s / 8, 2), gap = at_least(s / 12, 1);
    int ky0 = y + 3 + dh + at_least(s / 9, 2);
    int kx0 = dx + (dw - (3 * k + 2 * gap)) / 2;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            uint32_t col = (c == 2) ? 0xE0782A : 0x56627A;             /* operators in orange */
            box(kx0 + c * (k + gap), ky0 + r * (k + gap), k, k, col);
        }
}

static void icon_generic(const char *label, int x, int y, int s, uint32_t accent) {
    box(x, y, s, s, 0x10151F);
    box(x + 1, y + 1, s - 2, s - 2, accent);
    char ch = (label && label[0]) ? label[0] : '?';
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
    int scale = s >= 40 ? s / 20 : 1;
    int gx = x + (s - FONT_WIDTH * scale) / 2, gy = y + (s - FONT_HEIGHT * scale) / 2;
    font_draw_char_scaled(gx, gy, ch, C(0xFFFFFF), C(accent), scale, scale);
}

static int same(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

void icon_draw(const char *name, const char *label, int x, int y, int size, uint32_t accent) {
    if (size < 8) size = 8;
    if (name && same(name, "pong")) icon_pong(x, y, size);
    else if (name && same(name, "calculator")) icon_calculator(x, y, size);
    else icon_generic(label, x, y, size, accent);
}
