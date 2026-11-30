/* Drawing into a canvas: rectangles, lines, circles and text in the 8x16 font. No system calls here. */
#include <brack_gui.h>
#include <stdlib.h>
#include <string.h>

/* the same glyph table the kernel uses (src/display/font_table.inc) */
static const uint8_t font[128][16] = {
#include "../../src/display/font_table.inc"
};

int canvas_init(canvas_t *c, int width, int height) {
    c->pixels = 0; c->width = c->height = 0;
    if (width <= 0 || height <= 0 || (long)width * height > 64L * 1024 * 1024) return -1;
    c->pixels = calloc((size_t)width * (size_t)height, 4);
    if (!c->pixels) return -1;
    c->width = width; c->height = height;
    return 0;
}

void canvas_free(canvas_t *c) { free(c->pixels); c->pixels = 0; c->width = c->height = 0; }

void canvas_clear(canvas_t *c, uint32_t color) {
    for (long i = 0, n = (long)c->width * c->height; i < n; i++) c->pixels[i] = color;
}

void canvas_set_pixel(canvas_t *c, int x, int y, uint32_t color) {
    if ((unsigned)x < (unsigned)c->width && (unsigned)y < (unsigned)c->height) c->pixels[(size_t)y * (size_t)c->width + (size_t)x] = color;
}

uint32_t canvas_get_pixel(const canvas_t *c, int x, int y) {
    if ((unsigned)x < (unsigned)c->width && (unsigned)y < (unsigned)c->height) return c->pixels[(size_t)y * (size_t)c->width + (size_t)x];
    return 0;
}

void canvas_fill_rect(canvas_t *c, int x, int y, int w, int h, uint32_t color) {
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > c->width) x1 = c->width;
    if (y1 > c->height) y1 = c->height;
    for (int yy = y; yy < y1; yy++) {
        uint32_t *row = c->pixels + (size_t)yy * (size_t)c->width;
        for (int xx = x; xx < x1; xx++) row[xx] = color;
    }
}

void canvas_rect(canvas_t *c, int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    canvas_fill_rect(c, x, y, w, 1, color);
    canvas_fill_rect(c, x, y + h - 1, w, 1, color);
    canvas_fill_rect(c, x, y, 1, h, color);
    canvas_fill_rect(c, x + w - 1, y, 1, h, color);
}

void canvas_line(canvas_t *c, int x0, int y0, int x1, int y1, uint32_t color) {
    int dx = abs(x1 - x0), dy = -abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        canvas_set_pixel(c, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void canvas_fill_circle(canvas_t *c, int cx, int cy, int r, uint32_t color) {
    if (r < 0) return;
    for (int dy = -r; dy <= r; dy++) {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r + r) dx++;       /* +r rounds the edge so small circles look round */
        canvas_fill_rect(c, cx - dx, cy + dy, 2 * dx + 1, 1, color);
    }
}

int canvas_text_width(const char *text, int scale) {
    return (int)strlen(text) * 8 * (scale < 1 ? 1 : scale);
}

void canvas_text(canvas_t *c, int x, int y, const char *text, uint32_t color, int scale) {
    if (scale < 1) scale = 1;
    for (; *text; text++, x += 8 * scale) {
        unsigned char ch = (unsigned char)*text;
        if (ch >= 128) ch = '?';
        for (int gy = 0; gy < 16; gy++) {
            uint8_t bits = font[ch][gy];
            for (int gx = 0; gx < 8; gx++)
                if (bits & (0x80 >> gx)) canvas_fill_rect(c, x + gx * scale, y + gy * scale, scale, scale, color);
        }
    }
}

void canvas_text_centered(canvas_t *c, int x, int y, int w, int h, const char *text, uint32_t color, int scale) {
    if (scale < 1) scale = 1;
    canvas_text(c, x + (w - canvas_text_width(text, scale)) / 2, y + (h - 16 * scale) / 2, text, color, scale);
}
