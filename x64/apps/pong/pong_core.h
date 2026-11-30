/* The rules of Pong: no windows and no system calls, so they can be tested on a host.
 * You play the left paddle against the computer. First to 7 points wins. */
#ifndef PONG_CORE_H
#define PONG_CORE_H

#include <math.h>
#include <stdint.h>

#define PONG_W 480                 /* the court, in pixels */
#define PONG_H 320
#define PONG_PADDLE_W 8
#define PONG_PADDLE_H 56
#define PONG_PADDLE_MARGIN 16      /* distance from the side wall */
#define PONG_BALL 8                /* the ball is a square this big */
#define PONG_WIN_SCORE 7
#define PONG_SPEED_START 260.0     /* pixels per second */
#define PONG_SPEED_MAX 620.0
#define PONG_AI_SPEED 215.0        /* the computer is a little slower than the ball, so it can be beaten */
#define PONG_KEY_SPEED 380.0
#define PONG_MOUSE_SPEED 1100.0

enum { PONG_READY = 0, PONG_PLAYING, PONG_PAUSED, PONG_OVER };

typedef struct {
    double bx, by, vx, vy;         /* ball centre and velocity */
    double player_y, ai_y;         /* paddle centres */
    int score_player, score_ai;
    int state;
    int winner;                    /* 1 = player, 2 = computer (when state is PONG_OVER) */
    int resume_state;              /* what Pause returns to */
    double serve_wait;             /* seconds until an automatic serve after a point */
    int serve_dir;                 /* +1 towards the computer, -1 towards the player */
    int level;                     /* 1 easy, 2 normal, 3 hard: how fast the computer's paddle is */
    double ai_speed;
    uint32_t rng;
} pong_t;

static double pong_rand(pong_t *g) {              /* 0..1 */
    g->rng = g->rng * 1664525u + 1013904223u;
    return (double)(g->rng >> 8) / 16777216.0;
}

static double pong_clamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void pong_set_level(pong_t *g, int level) {
    static const double speeds[3] = { 165.0, PONG_AI_SPEED, 275.0 };
    if (level < 1) level = 1;
    if (level > 3) level = 3;
    g->level = level;
    g->ai_speed = speeds[level - 1];
}

static void pong_center_ball(pong_t *g) {
    g->bx = PONG_W / 2.0; g->by = PONG_H / 2.0; g->vx = 0; g->vy = 0;
}

static void pong_new_game(pong_t *g, uint32_t seed) {
    g->rng = seed ? seed : 1u;
    g->score_player = g->score_ai = 0;
    g->player_y = g->ai_y = PONG_H / 2.0;
    g->state = PONG_READY; g->winner = 0; g->resume_state = PONG_PLAYING;
    g->serve_wait = 0; g->serve_dir = 1;
    pong_set_level(g, 2);
    pong_center_ball(g);
}

/* Start over, keeping the difficulty */
static void pong_restart(pong_t *g) {
    int level = g->level;
    pong_new_game(g, g->rng);
    pong_set_level(g, level);
}

static void pong_serve(pong_t *g) {
    double angle = (pong_rand(g) - 0.5) * 0.9;          /* up to about 26 degrees off horizontal */
    g->vx = g->serve_dir * PONG_SPEED_START * cos(angle);
    g->vy = PONG_SPEED_START * sin(angle);
    g->state = PONG_PLAYING;
}

/* Space: serve, pause/resume, or start a new game */
static void pong_action(pong_t *g) {
    if (g->state == PONG_READY) pong_serve(g);
    else if (g->state == PONG_PLAYING) { g->resume_state = PONG_PLAYING; g->state = PONG_PAUSED; }
    else if (g->state == PONG_PAUSED) g->state = g->resume_state;
    else if (g->state == PONG_OVER) pong_restart(g);
}

static void pong_pause(pong_t *g) {                     /* the window lost the focus, or Esc was pressed */
    if (g->state == PONG_PLAYING) { g->resume_state = PONG_PLAYING; g->state = PONG_PAUSED; }
}

static void pong_point(pong_t *g, int to_player) {
    if (to_player) g->score_player++; else g->score_ai++;
    if (g->score_player >= PONG_WIN_SCORE || g->score_ai >= PONG_WIN_SCORE) {
        g->state = PONG_OVER;
        g->winner = g->score_player > g->score_ai ? 1 : 2;
        pong_center_ball(g);
        return;
    }
    g->serve_dir = to_player ? 1 : -1;                  /* the one who lost the point receives the serve */
    pong_center_ball(g);
    g->state = PONG_READY;
    g->serve_wait = 1.0;
}

static void pong_paddle_hit(pong_t *g, double paddle_y, int toward_right) {
    double off = pong_clamp((g->by - paddle_y) / (PONG_PADDLE_H / 2.0), -1.0, 1.0);
    double speed = sqrt(g->vx * g->vx + g->vy * g->vy) * 1.06;
    if (speed > PONG_SPEED_MAX) speed = PONG_SPEED_MAX;
    double angle = off * 1.0;                           /* up to about 57 degrees */
    g->vx = (toward_right ? 1 : -1) * speed * cos(angle);
    g->vy = speed * sin(angle);
}

static void pong_substep(pong_t *g, double dt) {
    g->bx += g->vx * dt;
    g->by += g->vy * dt;
    double half = PONG_BALL / 2.0;

    if (g->by < half) { g->by = half; g->vy = -g->vy; }
    if (g->by > PONG_H - half) { g->by = PONG_H - half; g->vy = -g->vy; }

    double left_face = PONG_PADDLE_MARGIN + PONG_PADDLE_W;                     /* right edge of the player's paddle */
    double right_face = PONG_W - PONG_PADDLE_MARGIN - PONG_PADDLE_W;           /* left edge of the computer's paddle */
    double ph = PONG_PADDLE_H / 2.0 + half;
    if (g->vx < 0 && g->bx - half <= left_face && g->bx + half >= PONG_PADDLE_MARGIN && fabs(g->by - g->player_y) <= ph) {
        g->bx = left_face + half;
        pong_paddle_hit(g, g->player_y, 1);
    } else if (g->vx > 0 && g->bx + half >= right_face && g->bx - half <= PONG_W - PONG_PADDLE_MARGIN && fabs(g->by - g->ai_y) <= ph) {
        g->bx = right_face - half;
        pong_paddle_hit(g, g->ai_y, 0);
    }

    if (g->bx < -half) pong_point(g, 0);
    else if (g->bx > PONG_W + half) pong_point(g, 1);
}

/* Advance the game by dt seconds.
 * mouse_y: where the pointer is (in court pixels), or < 0 if it is not over the court.
 * key_dir: -1 up, +1 down, 0 none (held keys). */
static void pong_step(pong_t *g, double dt, double mouse_y, int key_dir) {
    if (dt <= 0) return;
    if (dt > 0.05) dt = 0.05;                           /* after a stall, do not jump ahead */
    if (g->state == PONG_PAUSED) return;

    /* the player's paddle */
    double half_p = PONG_PADDLE_H / 2.0;
    if (key_dir) g->player_y += key_dir * PONG_KEY_SPEED * dt;
    else if (mouse_y >= 0) {
        double target = pong_clamp(mouse_y, half_p, PONG_H - half_p);
        double d = target - g->player_y, maxd = PONG_MOUSE_SPEED * dt;
        g->player_y += pong_clamp(d, -maxd, maxd);
    }
    g->player_y = pong_clamp(g->player_y, half_p, PONG_H - half_p);

    /* the computer's paddle follows the ball while it comes towards it, and drifts back to the middle otherwise */
    double aim = (g->state == PONG_PLAYING && g->vx > 0) ? g->by : PONG_H / 2.0;
    double d = aim - g->ai_y;
    if (fabs(d) > 6.0) g->ai_y += pong_clamp(d, -g->ai_speed * dt, g->ai_speed * dt);
    g->ai_y = pong_clamp(g->ai_y, half_p, PONG_H - half_p);

    if (g->state == PONG_READY && g->serve_wait > 0) {
        g->serve_wait -= dt;
        if (g->serve_wait <= 0) pong_serve(g);
        return;
    }
    if (g->state != PONG_PLAYING) return;

    /* small steps so a fast ball cannot jump through a paddle */
    int n = (int)(dt / 0.004) + 1;
    for (int i = 0; i < n && g->state == PONG_PLAYING; i++) pong_substep(g, dt / n);
}

#endif
