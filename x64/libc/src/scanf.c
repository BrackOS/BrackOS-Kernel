#include "internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdarg.h>
#include <limits.h>

typedef struct { const char *s; FILE *f; int pos; } src_t;
static int sget(src_t *r) {
    int c;
    if (r->f) c = fgetc(r->f);
    else { c = (unsigned char)*r->s; if (c) r->s++; else c = EOF; }
    if (c != EOF) r->pos++;
    return c;
}
static void sunget(src_t *r, int c) {
    if (c == EOF) return;
    r->pos--;
    if (r->f) ungetc(c, r->f); else r->s--;
}

static int vscan(src_t *r, const char *fmt, va_list ap) {
    int count = 0, failed_input = 0;
    for (const char *p = fmt; *p; p++) {
        if (isspace((unsigned char)*p)) {
            int c;
            while ((c = sget(r)) != EOF && isspace(c)) ;
            sunget(r, c);
            continue;
        }
        if (*p != '%') {
            int c = sget(r);
            if (c != (unsigned char)*p) { sunget(r, c); if (c == EOF && count == 0) failed_input = 1; goto done; }
            continue;
        }
        p++;
        int suppress = 0, width = 0, lng = 0;
        if (*p == '*') { suppress = 1; p++; }
        while (isdigit((unsigned char)*p)) width = width * 10 + (*p++ - '0');
        for (;; p++) {
            if (*p == 'h') lng = lng == -1 ? -2 : -1; else if (*p == 'l') lng = lng == 1 ? 2 : 1;
            else if (*p == 'z' || *p == 'j' || *p == 't') lng = 2; else if (*p == 'L') lng = 3; else break;
        }
        char conv = *p;
        if (!conv) break;
        if (conv == '%') { int c; while ((c = sget(r)) != EOF && isspace(c)) ; if (c != '%') { sunget(r, c); goto done; } continue; }
        if (conv == 'n') { if (!suppress) *va_arg(ap, int *) = r->pos; continue; }
        if (conv != 'c' && conv != '[') { int c; while ((c = sget(r)) != EOF && isspace(c)) ; sunget(r, c); }
        int maxw = width ? width : INT_MAX;
        char buf[512];
        int n = 0, c;

        if (conv == 'c') {
            if (!width) maxw = 1;
            char *dst = suppress ? NULL : va_arg(ap, char *);
            int got = 0;
            while (got < maxw && (c = sget(r)) != EOF) { if (dst) dst[got] = (char)c; got++; }
            if (got < maxw) { if (got == 0 && count == 0) failed_input = 1; if (got == 0) goto done; }
            if (!suppress) count++;
        } else if (conv == 's') {
            char *dst = suppress ? NULL : va_arg(ap, char *);
            while (n < maxw && (c = sget(r)) != EOF) { if (isspace(c)) { sunget(r, c); break; } if (dst) dst[n] = (char)c; n++; }
            if (n == 0) { if (count == 0 && r->f == NULL && !*r->s) failed_input = 1; goto done; }
            if (dst) dst[n] = 0;
            if (!suppress) count++;
        } else if (conv == '[') {
            p++;
            int invert = 0;
            if (*p == '^') { invert = 1; p++; }
            const char *set = p;
            if (*p == ']') p++;
            while (*p && *p != ']') p++;
            size_t setlen = (size_t)(p - set);
            char *dst = suppress ? NULL : va_arg(ap, char *);
            while (n < maxw && (c = sget(r)) != EOF) {
                int in = 0;
                for (size_t i = 0; i < setlen; i++) {
                    if (i + 2 < setlen && set[i + 1] == '-') { if (c >= (unsigned char)set[i] && c <= (unsigned char)set[i + 2]) in = 1; i += 2; }
                    else if ((unsigned char)set[i] == c) in = 1;
                }
                if (in == invert) { sunget(r, c); break; }
                if (dst) dst[n] = (char)c;
                n++;
            }
            if (n == 0) goto done;
            if (dst) dst[n] = 0;
            if (!suppress) count++;
        } else if (strchr("diuoxXp", conv)) {
            int base = conv == 'd' || conv == 'u' ? 10 : conv == 'o' ? 8 : conv == 'i' ? 0 : 16;
            c = sget(r);
            if (c == '+' || c == '-') { buf[n++] = (char)c; c = sget(r); }
            if (c == '0' && n < maxw - 1 && (base == 0 || base == 16)) {
                int c2 = sget(r);
                if (c2 == 'x' || c2 == 'X') { buf[n++] = '0'; buf[n++] = 'x'; c = sget(r); base = 16; }
                else { sunget(r, c2); }
            }
            int digits = 0;
            while (c != EOF && n < maxw && n < (int)sizeof(buf) - 1) {
                int d = isdigit(c) ? c - '0' : isalpha(c) ? tolower(c) - 'a' + 10 : 99;
                int b = base == 0 ? 10 : base;
                if (d >= b) break;
                buf[n++] = (char)c; digits++;
                c = sget(r);
            }
            sunget(r, c);
            if (!digits) { if (c == EOF && count == 0) failed_input = 1; goto done; }
            buf[n] = 0;
            if (suppress) continue;
            if (conv == 'd' || conv == 'i') {
                long long v = strtoll(buf, NULL, base);
                if (lng == 2) *va_arg(ap, long long *) = v; else if (lng == 1) *va_arg(ap, long *) = (long)v;
                else if (lng == -1) *va_arg(ap, short *) = (short)v; else if (lng == -2) *va_arg(ap, signed char *) = (signed char)v;
                else *va_arg(ap, int *) = (int)v;
            } else if (conv == 'p') {
                *va_arg(ap, void **) = (void *)(uintptr_t)strtoull(buf, NULL, 16);
            } else {
                unsigned long long v = strtoull(buf, NULL, base);
                if (lng == 2) *va_arg(ap, unsigned long long *) = v; else if (lng == 1) *va_arg(ap, unsigned long *) = (unsigned long)v;
                else if (lng == -1) *va_arg(ap, unsigned short *) = (unsigned short)v; else if (lng == -2) *va_arg(ap, unsigned char *) = (unsigned char)v;
                else *va_arg(ap, unsigned *) = (unsigned)v;
            }
            count++;
        } else if (strchr("aAeEfFgG", conv)) {
            c = sget(r);
            if (c == '+' || c == '-') { buf[n++] = (char)c; c = sget(r); }
            int digits = 0, dot = 0, ex = 0;
            if (c == 'i' || c == 'I' || c == 'n' || c == 'N') {            /* inf / nan */
                while (c != EOF && isalpha(c) && n < 40 && n < maxw) { buf[n++] = (char)c; c = sget(r); }
                digits = 1;
            } else while (c != EOF && n < maxw && n < (int)sizeof(buf) - 1) {
                if (isdigit(c)) digits++;
                else if (c == '.' && !dot && !ex) dot = 1;
                else if ((c == 'e' || c == 'E') && digits && !ex) { ex = 1; buf[n++] = (char)c; c = sget(r); if (c == '+' || c == '-') { buf[n++] = (char)c; c = sget(r); } continue; }
                else break;
                buf[n++] = (char)c;
                c = sget(r);
            }
            sunget(r, c);
            if (!digits) { if (c == EOF && count == 0) failed_input = 1; goto done; }
            buf[n] = 0;
            if (suppress) continue;
            if (lng == 3) *va_arg(ap, long double *) = strtold(buf, NULL);
            else if (lng == 1) *va_arg(ap, double *) = strtod(buf, NULL);
            else *va_arg(ap, float *) = strtof(buf, NULL);
            count++;
        } else goto done;                                   /* unknown conversion */
    }
done:
    return (count == 0 && failed_input) ? EOF : count;
}

int vsscanf(const char *s, const char *fmt, va_list ap) { src_t r = { s, NULL, 0 }; return vscan(&r, fmt, ap); }
int vfscanf(FILE *f, const char *fmt, va_list ap) { src_t r = { NULL, f, 0 }; return vscan(&r, fmt, ap); }
int sscanf(const char *s, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vsscanf(s, fmt, ap); va_end(ap); return r; }
int fscanf(FILE *f, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfscanf(f, fmt, ap); va_end(ap); return r; }
int scanf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfscanf(stdin, fmt, ap); va_end(ap); return r; }
