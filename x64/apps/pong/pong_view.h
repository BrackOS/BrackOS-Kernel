/* How Pong looks. Draws the court into a canvas of PONG_W x PONG_H. */
#ifndef PONG_VIEW_H
#define PONG_VIEW_H

#include <stdio.h>
#include <brack_gui.h>
#include "pong_core.h"

static void pong_draw(canvas_t *cv, const pong_t *g) {
    const uint32_t BG = RGB(16, 24, 40), LINE = RGB(70, 90, 130), WHITE = RGB(255, 255, 255), BALL = RGB(255, 211, 78), DIM = RGB(150, 165, 195);
    canvas_clear(cv, BG);
    canvas_rect(cv, 0, 0, PONG_W, PONG_H, LINE);
    for (int y = 6; y < PONG_H - 6; y += 16) canvas_fill_rect(cv, PONG_W / 2 - 1, y, 3, 8, LINE);    /* centre line */

    char s[16];
    snprintf(s, sizeof(s), "%d", g->score_player);
    canvas_text(cv, PONG_W / 2 - 40 - canvas_text_width(s, 2), 18, s, WHITE, 2);
    snprintf(s, sizeof(s), "%d", g->score_ai);
    canvas_text(cv, PONG_W / 2 + 40, 18, s, WHITE, 2);

    canvas_fill_rect(cv, PONG_PADDLE_MARGIN, (int)(g->player_y - PONG_PADDLE_H / 2.0), PONG_PADDLE_W, PONG_PADDLE_H, WHITE);
    canvas_fill_rect(cv, PONG_W - PONG_PADDLE_MARGIN - PONG_PADDLE_W, (int)(g->ai_y - PONG_PADDLE_H / 2.0), PONG_PADDLE_W, PONG_PADDLE_H, WHITE);
    canvas_fill_rect(cv, (int)(g->bx - PONG_BALL / 2.0), (int)(g->by - PONG_BALL / 2.0), PONG_BALL, PONG_BALL, BALL);

    const char *msg = 0, *sub = 0, *sub2 = 0;
    if (g->state == PONG_READY && g->serve_wait <= 0 && g->score_player + g->score_ai == 0) { msg = "PONG"; sub = "Move: mouse, or Up/Down (W/S) keys"; sub2 = "Space: serve    Esc: pause    R: restart"; }
    else if (g->state == PONG_PAUSED) { msg = "PAUSED"; sub = "Space: continue"; sub2 = "R: restart"; }
    else if (g->state == PONG_OVER) { msg = g->winner == 1 ? "YOU WIN!" : "COMPUTER WINS"; sub = "Space: play again"; }
    if (msg) {
        canvas_fill_rect(cv, 40, PONG_H / 2 - 60, PONG_W - 80, 120, RGB(10, 16, 28));
        canvas_rect(cv, 40, PONG_H / 2 - 60, PONG_W - 80, 120, LINE);
        canvas_text_centered(cv, 40, PONG_H / 2 - 54, PONG_W - 80, 40, msg, WHITE, 2);
        canvas_text_centered(cv, 40, PONG_H / 2 - 8, PONG_W - 80, 16, sub, DIM, 1);
        if (sub2) canvas_text_centered(cv, 40, PONG_H / 2 + 12, PONG_W - 80, 16, sub2, DIM, 1);
        static const char *const names[3] = { "Easy", "Normal", "Hard" };
        char lv[48];
        snprintf(lv, sizeof(lv), "Level: %s   (keys 1 2 3)", names[(g->level >= 1 && g->level <= 3 ? g->level : 2) - 1]);
        canvas_text_centered(cv, 40, PONG_H / 2 + 34, PONG_W - 80, 16, lv, WHITE, 1);
    }
}

#endif
