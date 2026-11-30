#include "cursor.h"
#include "fb.h"

/* The mouse pointer: a classic 12x19 arrow, white inside with a black outline. The hot spot is the top
 * left pixel. ('#' = outline, '.' = fill, ' ' = see-through) */
static const char *const arrow[CURSOR_HEIGHT] = {
    "#           ",
    "##          ",
    "#.#         ",
    "#..#        ",
    "#...#       ",
    "#....#      ",
    "#.....#     ",
    "#......#    ",
    "#.......#   ",
    "#........#  ",
    "#.....##### ",
    "#..#..#     ",
    "#.# #..#    ",
    "##  #..#    ",
    "#    #..#   ",
    "     #..#   ",
    "      #..#  ",
    "      #..#  ",
    "       ##   ",
};

static uint32_t fill_color = 0, outline_color = 0;
static int cursor_visible = 0;
static int cursor_x = 0, cursor_y = 0;
static uint32_t under[CURSOR_WIDTH * CURSOR_HEIGHT];    /* the pixels the pointer covers */

void cursor_init(void) {
    fill_color = fb_make_color(255, 255, 255);
    outline_color = fb_make_color(0, 0, 0);
    cursor_visible = 0;
}

/* Put back the pixels the pointer was covering. This only changes the back buffer: whoever calls it
 * decides when the screen is updated, so the screen never shows the pointer half way moved. */
static void restore_under(void) {
    for (int row = 0; row < CURSOR_HEIGHT; row++)
        for (int col = 0; col < CURSOR_WIDTH; col++)
            if (arrow[row][col] != ' ') fb_set_pixel(cursor_x + col, cursor_y + row, under[row * CURSOR_WIDTH + col]);
}

void cursor_hide(void) {
    if (!cursor_visible) return;
    restore_under();
    cursor_visible = 0;
    fb_present();
}

/* The screen was redrawn under us: do not restore stale pixels */
void cursor_forget(void) {
    cursor_visible = 0;
}

void cursor_draw(int x, int y) {
    if (cursor_visible) restore_under();                /* no screen update yet */
    cursor_x = x;
    cursor_y = y;

    for (int row = 0; row < CURSOR_HEIGHT; row++)
        for (int col = 0; col < CURSOR_WIDTH; col++)
            under[row * CURSOR_WIDTH + col] = fb_get_pixel(x + col, y + row);
    for (int row = 0; row < CURSOR_HEIGHT; row++)
        for (int col = 0; col < CURSOR_WIDTH; col++) {
            char c = arrow[row][col];
            if (c != ' ') fb_set_pixel(x + col, y + row, c == '#' ? outline_color : fill_color);
        }
    cursor_visible = 1;
    fb_present();                                       /* one update shows the old spot cleared and the new one drawn */
}

void cursor_update(int x, int y) {
    cursor_draw(x, y);
}

void cursor_set_color(uint32_t color) {
    fill_color = color;
}
