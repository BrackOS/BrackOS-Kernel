/* How the calculator looks and where its buttons are. Pure drawing and arithmetic on a canvas. */
#ifndef CALC_VIEW_H
#define CALC_VIEW_H

#include <brack_gui.h>
#include "calc_core.h"

#define CALC_W 254
#define CALC_H 374
#define BTN_W 56
#define BTN_H 50
#define BTN_GAP 6
#define BTN_X0 6
#define BTN_Y0 94
#define DISPLAY_H 80

typedef struct { const char *label; int key; int col, row, span; int kind; } calc_button_t;   /* kind: 0 number, 1 function, 2 operator, 3 equals */

static const calc_button_t calc_buttons[] = {
    { "C", 'C', 0, 0, 1, 1 }, { "+/-", 'N', 1, 0, 1, 1 }, { "%", '%', 2, 0, 1, 1 }, { "/", '/', 3, 0, 1, 2 },
    { "7", '7', 0, 1, 1, 0 }, { "8", '8', 1, 1, 1, 0 }, { "9", '9', 2, 1, 1, 0 }, { "x", '*', 3, 1, 1, 2 },
    { "4", '4', 0, 2, 1, 0 }, { "5", '5', 1, 2, 1, 0 }, { "6", '6', 2, 2, 1, 0 }, { "-", '-', 3, 2, 1, 2 },
    { "1", '1', 0, 3, 1, 0 }, { "2", '2', 1, 3, 1, 0 }, { "3", '3', 2, 3, 1, 0 }, { "+", '+', 3, 3, 1, 2 },
    { "0", '0', 0, 4, 2, 0 }, { ".", '.', 2, 4, 1, 0 }, { "=", '=', 3, 4, 1, 3 },
};
#define CALC_BUTTONS ((int)(sizeof(calc_buttons) / sizeof(calc_buttons[0])))

static void calc_button_rect(int i, int *x, int *y, int *w, int *h) {
    const calc_button_t *b = &calc_buttons[i];
    *x = BTN_X0 + b->col * (BTN_W + BTN_GAP);
    *y = BTN_Y0 + b->row * (BTN_H + BTN_GAP);
    *w = b->span * BTN_W + (b->span - 1) * BTN_GAP;
    *h = BTN_H;
}

/* Index of the button under a point, or -1 */
static int calc_button_at(int px, int py) {
    for (int i = 0; i < CALC_BUTTONS; i++) {
        int x, y, w, h;
        calc_button_rect(i, &x, &y, &w, &h);
        if (px >= x && px < x + w && py >= y && py < y + h) return i;
    }
    return -1;
}

/* The key a keyboard character stands for, or 0 */
static int calc_key_from_char(int ch) {
    if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '+' || ch == '-' || ch == '*' || ch == '/' || ch == '%') return ch;
    if (ch == ',') return '.';
    if (ch == 'x' || ch == 'X') return '*';
    if (ch == '=' || ch == '\n') return '=';
    if (ch == 'c' || ch == 'C' || ch == GUI_KEY_ESC) return 'C';
    if (ch == '\b' || ch == GUI_KEY_DELETE) return 'B';
    return 0;
}

static void calc_draw(canvas_t *cv, const calc_t *c, int pressed) {
    const uint32_t BG = RGB(30, 35, 48), DISP = RGB(18, 22, 31), TXT = RGB(255, 255, 255), DIM = RGB(140, 150, 170);
    canvas_clear(cv, BG);
    canvas_fill_rect(cv, BTN_X0, 6, CALC_W - 2 * BTN_X0, DISPLAY_H, DISP);

    char expr[48];
    calc_expression(c, expr, sizeof(expr));
    if (expr[0]) canvas_text(cv, CALC_W - BTN_X0 - 8 - canvas_text_width(expr, 1), 12, expr, DIM, 1);

    int n = (int)strlen(c->display);
    int scale = (n * 16 <= CALC_W - 2 * BTN_X0 - 16) ? 2 : 1;
    if (n * 8 > CALC_W - 2 * BTN_X0 - 16) scale = 1;
    int tw = canvas_text_width(c->display, scale);
    canvas_text(cv, CALC_W - BTN_X0 - 8 - tw, 6 + DISPLAY_H - 14 - 16 * scale, c->display, c->error ? RGB(255, 120, 120) : TXT, scale);

    for (int i = 0; i < CALC_BUTTONS; i++) {
        int x, y, w, h;
        calc_button_rect(i, &x, &y, &w, &h);
        uint32_t col;
        switch (calc_buttons[i].kind) {
        case 1: col = RGB(86, 98, 122); break;
        case 2: col = RGB(224, 120, 42); break;
        case 3: col = RGB(74, 144, 217); break;
        default: col = RGB(58, 66, 86); break;
        }
        if (i == pressed) col = RGB(((col >> 16) & 255) + 40 > 255 ? 255 : ((col >> 16) & 255) + 40,
                                    ((col >> 8) & 255) + 40 > 255 ? 255 : ((col >> 8) & 255) + 40,
                                    (col & 255) + 40 > 255 ? 255 : (col & 255) + 40);
        canvas_fill_rect(cv, x, y, w, h, col);
        canvas_text_centered(cv, x, y, w, h, calc_buttons[i].label, TXT, 1);
    }
}

#endif
