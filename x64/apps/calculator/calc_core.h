/* The calculator's brain: no windows, no system calls, so it is easy to test.
 * It works like a simple pocket calculator: operations are done as soon as the next one is typed
 * (2 + 3 * 4 = gives 20), and "=" repeats nothing. */
#ifndef CALC_CORE_H
#define CALC_CORE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    double acc;              /* result so far */
    char op;                 /* pending operation: + - * / or 0 */
    char entry[24];          /* the number being typed */
    int has_entry;
    int error;               /* division by zero: only C clears it */
    int fresh;               /* the last key was =, so a digit starts a new calculation */
    char display[40];
} calc_t;

static void calc_format(char *out, size_t cap, double v) {
    if (v == 0) v = 0;                                  /* no "-0" */
    snprintf(out, cap, "%.12g", v);
}

static void calc_refresh(calc_t *c) {
    if (c->error) { strcpy(c->display, "Error"); return; }
    if (c->has_entry) { snprintf(c->display, sizeof(c->display), "%s", c->entry); return; }
    calc_format(c->display, sizeof(c->display), c->acc);
}

static void calc_init(calc_t *c) {
    memset(c, 0, sizeof(*c));
    calc_refresh(c);
}

static double calc_apply(calc_t *c, double a, char op, double b) {
    switch (op) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    case '/': if (b == 0) { c->error = 1; return 0; } return a / b;
    }
    return b;
}

static int calc_digits(const char *s) {
    int n = 0;
    for (; *s; s++) if (*s >= '0' && *s <= '9') n++;
    return n;
}

static void calc_start_entry(calc_t *c) {
    if (c->fresh) { c->acc = 0; c->op = 0; c->fresh = 0; }
    if (!c->has_entry) { c->entry[0] = 0; c->has_entry = 1; }
}

/* key: '0'..'9' '.' '+' '-' '*' '/' '=' 'C' (clear) 'B' (backspace) 'N' (+/-) '%' */
static void calc_press(calc_t *c, int key) {
    if (key == 'C') { calc_init(c); return; }
    if (c->error) return;

    if (key >= '0' && key <= '9') {
        calc_start_entry(c);
        size_t n = strlen(c->entry);
        if (calc_digits(c->entry) >= 15) return;
        if (strcmp(c->entry, "0") == 0) n = 0;                      /* 0 then 7 is 7, not 07 */
        else if (strcmp(c->entry, "-0") == 0) n = 1;
        c->entry[n] = (char)key; c->entry[n + 1] = 0;
    } else if (key == '.') {
        calc_start_entry(c);
        if (strchr(c->entry, '.')) return;
        if (c->entry[0] == 0) strcpy(c->entry, "0");
        else if (strcmp(c->entry, "-") == 0) strcpy(c->entry, "-0");
        strcat(c->entry, ".");
    } else if (key == 'B') {
        if (!c->has_entry) return;
        size_t n = strlen(c->entry);
        if (n) c->entry[n - 1] = 0;
        if (c->entry[0] == 0 || strcmp(c->entry, "-") == 0) strcpy(c->entry, "0");
    } else if (key == 'N') {
        if (c->has_entry) {
            if (strcmp(c->entry, "0") == 0) return;
            if (c->entry[0] == '-') memmove(c->entry, c->entry + 1, strlen(c->entry));
            else { memmove(c->entry + 1, c->entry, strlen(c->entry) + 1); c->entry[0] = '-'; }
        } else c->acc = -c->acc;
    } else if (key == '%') {
        if (c->has_entry) { char t[24]; calc_format(t, sizeof(t), strtod(c->entry, 0) / 100); snprintf(c->entry, sizeof(c->entry), "%s", t); }
        else c->acc /= 100;
    } else if (key == '+' || key == '-' || key == '*' || key == '/') {
        c->fresh = 0;
        if (c->has_entry) {
            double v = strtod(c->entry, 0);
            c->acc = c->op ? calc_apply(c, c->acc, c->op, v) : v;
            c->has_entry = 0;
        }
        c->op = (char)key;                                          /* pressing two operators in a row replaces the first */
    } else if (key == '=') {
        if (c->op) {
            double rhs = c->has_entry ? strtod(c->entry, 0) : c->acc;
            c->acc = calc_apply(c, c->acc, c->op, rhs);
            c->op = 0;
        } else if (c->has_entry) c->acc = strtod(c->entry, 0);
        c->has_entry = 0;
        c->fresh = 1;
    }
    calc_refresh(c);
}

/* The small line above the number: the result so far and the operation waiting, e.g. "12 +" */
static void calc_expression(const calc_t *c, char *out, size_t cap) {
    out[0] = 0;
    if (!c->op || c->error) return;
    char t[40];
    calc_format(t, sizeof(t), c->acc);
    snprintf(out, cap, "%s %c", t, c->op);
}

#endif
