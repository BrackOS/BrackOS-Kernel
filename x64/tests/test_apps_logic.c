/* Host test for the logic of the apps (apps/calculator/calc_core.h and apps/pong/pong_core.h). */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "../apps/calculator/calc_core.h"
#include "../apps/pong/pong_core.h"

static int failures, checks;
#define CHECK(c, name) do { checks++; if (!(c)) { failures++; printf("FAIL  %s (line %d)\n", name, __LINE__); } } while (0)

/* Press a sequence of keys written as a string (N = +/-, B = backspace, C = clear) and return the display */
static const char *keys(const char *seq) {
    static calc_t c;
    calc_init(&c);
    for (; *seq; seq++) calc_press(&c, *seq);
    return c.display;
}
#define CALC(seq, expect) do { const char *got = keys(seq); checks++; if (strcmp(got, expect)) { failures++; printf("FAIL  calc %s = %s (wanted %s)\n", seq, got, expect); } } while (0)

static void test_calculator(void) {
    CALC("", "0");
    CALC("7", "7");
    CALC("12+30=", "42");
    CALC("7*8=", "56");
    CALC("9-10=", "-1");
    CALC("1/3=", "0.333333333333");
    CALC("2/3=", "0.666666666667");
    CALC("0.1+0.2=", "0.3");
    CALC("5/0=", "Error");
    CALC("5/0=7", "Error");                    /* an error stays until C */
    CALC("5/0=C7", "7");
    CALC("2+3*4=", "20");                      /* operations happen as typed, like a pocket calculator */
    CALC("2+3", "3");                          /* while typing, the display shows the number being typed */
    CALC("2+3+", "5");                         /* ...and a new operator shows the result so far */
    CALC("5+*3=", "15");                       /* the second operator replaces the first */
    CALC("5+=", "10");                         /* = with no second number uses the first twice */
    CALC("5+3=+2=", "10");                     /* carries on from the result */
    CALC("5+3=7", "7");                        /* a digit after = starts fresh */
    CALC("5+3=7+1=", "8");
    CALC("007", "7");
    CALC("0.5", "0.5");
    CALC(".5", "0.5");
    CALC("1.5.3", "1.53");                     /* a second decimal point is ignored */
    CALC("5N", "-5");
    CALC("5NN", "5");
    CALC("0N", "0");
    CALC("5N+3=", "-2");
    CALC("3+5N=", "-2");
    CALC("50%", "0.5");
    CALC("200*50%=", "100");
    CALC("12B", "1");
    CALC("1B", "0");
    CALC("B", "0");
    CALC("123456789012345678", "123456789012345");   /* 15 digits at most */
    CALC("999999999999*10=", "9.99999999999e+12");     /* 12 significant digits are shown */
    CALC("100000*100000=", "10000000000");
    CALC("100000*1000000=", "100000000000");
    CALC("1000000*1000000=", "1e+12");
    CALC("1/3*3=", "1");
    CALC("0-0=", "0");
    CALC("0*5N=", "0");                        /* no negative zero */
    CALC("2+3=C", "0");
    CALC("4+5=*2=", "18");
    CALC("-5", "5");                           /* a leading minus is an operator: 0 - 5 */
    CALC("N5", "5");
    CALC("5=", "5");
    CALC("12+", "12");

    calc_t c; calc_init(&c);
    calc_press(&c, '1'); calc_press(&c, '2'); calc_press(&c, '+');
    char e[48]; calc_expression(&c, e, sizeof e);
    CHECK(!strcmp(e, "12 +"), "expression line shows the result so far and the operator");
    calc_press(&c, '=');
    calc_expression(&c, e, sizeof e);
    CHECK(e[0] == 0, "expression line is empty after =");
}

static void play(pong_t *g, double seconds, double mouse_y, int key_dir) {
    for (double t = 0; t < seconds; t += 1.0 / 60) pong_step(g, 1.0 / 60, mouse_y, key_dir);
}

static void test_pong(void) {
    pong_t g;
    pong_new_game(&g, 7);
    CHECK(g.state == PONG_READY && g.score_player == 0 && g.score_ai == 0, "new game waits for the serve");
    CHECK(g.vx == 0 && g.vy == 0, "the ball is still before the serve");

    pong_action(&g);
    CHECK(g.state == PONG_PLAYING && g.vx > 0, "Space serves towards the computer first");
    double speed = sqrt(g.vx * g.vx + g.vy * g.vy);
    CHECK(fabs(speed - PONG_SPEED_START) < 1e-6, "the serve has the starting speed");

    pong_action(&g);
    CHECK(g.state == PONG_PAUSED, "Space pauses");
    double bx = g.bx; play(&g, 1.0, -1, 0);
    CHECK(g.bx == bx, "nothing moves while paused");
    pong_action(&g);
    CHECK(g.state == PONG_PLAYING, "Space resumes");
    pong_pause(&g); CHECK(g.state == PONG_PAUSED, "losing focus pauses");
    pong_pause(&g); CHECK(g.state == PONG_PAUSED, "pausing twice is harmless");
    pong_action(&g);

    /* top and bottom walls */
    pong_new_game(&g, 3);
    g.state = PONG_PLAYING; g.bx = 240; g.by = 10; g.vx = 0.001; g.vy = -200;
    pong_step(&g, 0.05, -1, 0);
    CHECK(g.vy > 0 && g.by >= PONG_BALL / 2.0, "the ball bounces off the top wall");
    g.by = PONG_H - 10; g.vy = 200;
    pong_step(&g, 0.05, -1, 0);
    CHECK(g.vy < 0 && g.by <= PONG_H - PONG_BALL / 2.0, "the ball bounces off the bottom wall");

    /* the player's paddle sends the ball back, a bit faster, angled by where it hit */
    pong_new_game(&g, 3);
    g.state = PONG_PLAYING; g.player_y = 160; g.bx = PONG_PADDLE_MARGIN + PONG_PADDLE_W + 12; g.by = 160; g.vx = -300; g.vy = 0;
    pong_step(&g, 0.05, -1, 0);
    CHECK(g.vx > 0, "a paddle hit reverses the ball");
    CHECK(fabs(sqrt(g.vx * g.vx + g.vy * g.vy) - 318.0) < 1.0, "each hit speeds the ball up by 6 percent");
    CHECK(fabs(g.vy) < 1e-6, "a hit in the middle of the paddle goes straight");
    pong_new_game(&g, 3);
    g.state = PONG_PLAYING; g.player_y = 160; g.bx = PONG_PADDLE_MARGIN + PONG_PADDLE_W + 6; g.by = 160 + 25; g.vx = -300; g.vy = 0;
    pong_step(&g, 0.02, -1, 0);
    CHECK(g.vx > 0 && g.vy > 50, "a hit near the bottom of the paddle sends the ball downwards");

    /* a fast ball cannot tunnel through a paddle */
    pong_new_game(&g, 3);
    g.state = PONG_PLAYING; g.player_y = 160; g.bx = 120; g.by = 160; g.vx = -PONG_SPEED_MAX; g.vy = 0;
    for (int i = 0; i < 20; i++) pong_step(&g, 0.05, -1, 0);
    CHECK(g.score_ai == 0 && g.score_player == 0, "a ball at top speed is still stopped by the paddle");

    /* missing the ball gives the opponent a point and the loser serves next */
    pong_new_game(&g, 3);
    g.state = PONG_PLAYING; g.player_y = 40; g.bx = 60; g.by = 280; g.vx = -300; g.vy = 0;
    play(&g, 1.0, 40, 0);
    CHECK(g.score_ai == 1 && g.score_player == 0, "missing the ball scores for the computer");
    CHECK(g.state == PONG_READY && g.serve_dir == -1, "after a point the ball waits, to be served to the player who lost it");
    play(&g, 0.3, -1, 0);
    CHECK(g.state == PONG_PLAYING && g.vx < 0, "the serve happens by itself, a second after the point");

    /* the computer misses a ball that is too fast and far away */
    pong_new_game(&g, 3);
    g.state = PONG_PLAYING; g.ai_y = 40; g.bx = 400; g.by = 300; g.vx = 560; g.vy = 0;
    play(&g, 0.5, -1, 0);
    CHECK(g.score_player == 1, "the computer can be beaten");

    /* the winner and a new game */
    pong_new_game(&g, 3);
    g.score_player = PONG_WIN_SCORE - 1;
    g.state = PONG_PLAYING; g.ai_y = 40; g.bx = 400; g.by = 300; g.vx = 560; g.vy = 0;
    play(&g, 0.5, -1, 0);
    CHECK(g.state == PONG_OVER && g.winner == 1 && g.score_player == PONG_WIN_SCORE, "seven points win the game");
    pong_action(&g);
    CHECK(g.state == PONG_READY && g.score_player == 0 && g.score_ai == 0, "Space after the game starts a new one");
    pong_new_game(&g, 3); g.score_ai = PONG_WIN_SCORE - 1; g.state = PONG_PLAYING; g.player_y = 30; g.bx = 40; g.by = 300; g.vx = -300; g.vy = 0;
    play(&g, 0.5, 30, 0);
    CHECK(g.state == PONG_OVER && g.winner == 2, "the computer can win too");

    /* paddle control */
    pong_new_game(&g, 3);
    double y0 = g.player_y; play(&g, 0.2, -1, -1);
    CHECK(g.player_y < y0 - 50, "the Up key moves the paddle up");
    play(&g, 5, -1, -1); CHECK(g.player_y == PONG_PADDLE_H / 2.0, "the paddle stops at the top wall");
    play(&g, 5, -1, 1);  CHECK(g.player_y == PONG_H - PONG_PADDLE_H / 2.0, "the paddle stops at the bottom wall");
    play(&g, 1, 100, 0); CHECK(fabs(g.player_y - 100) < 1e-6, "the paddle follows the mouse");
    play(&g, 1, 5000, 0); CHECK(g.player_y == PONG_H - PONG_PADDLE_H / 2.0, "the mouse cannot drag the paddle off the court");
    double y1 = g.player_y; play(&g, 1, -1, 0); CHECK(g.player_y == y1, "with no mouse and no key the paddle stays");

    /* the computer follows the ball */
    pong_new_game(&g, 3);
    g.state = PONG_PLAYING; g.bx = 300; g.by = 60; g.vx = 5; g.vy = 0; g.ai_y = 240;
    play(&g, 0.5, -1, 0);
    CHECK(g.ai_y < 200, "the computer's paddle moves towards the ball");
    CHECK(240 - g.ai_y <= PONG_AI_SPEED * 0.55, "...but not faster than its speed limit");

    /* difficulty */
    pong_new_game(&g, 3);
    CHECK(g.level == 2 && g.ai_speed == PONG_AI_SPEED, "a new game starts at Normal");
    pong_set_level(&g, 1); double easy = g.ai_speed;
    pong_set_level(&g, 3); double hard = g.ai_speed;
    CHECK(easy < PONG_AI_SPEED && hard > PONG_AI_SPEED, "Easy is slower and Hard faster than Normal");
    pong_set_level(&g, 0); CHECK(g.level == 1, "levels below 1 count as Easy");
    pong_set_level(&g, 9); CHECK(g.level == 3, "levels above 3 count as Hard");
    pong_new_game(&g, 3); pong_set_level(&g, 3);
    g.state = PONG_PLAYING; g.bx = 300; g.by = 60; g.vx = 5; g.vy = 0; g.ai_y = 240;
    play(&g, 0.5, -1, 0);
    CHECK(240 - g.ai_y > PONG_AI_SPEED * 0.5 + 5 && 240 - g.ai_y <= hard * 0.55, "on Hard the computer's paddle really is faster");
    g.score_player = 3; g.score_ai = 4;
    pong_restart(&g);
    CHECK(g.level == 3 && g.score_player == 0 && g.score_ai == 0 && g.state == PONG_READY, "restarting keeps the level and clears the score");
    g.score_ai = PONG_WIN_SCORE; g.state = PONG_OVER; g.winner = 2;
    pong_action(&g);
    CHECK(g.level == 3 && g.state == PONG_READY && g.score_ai == 0, "playing again after the game keeps the level");

    /* a long random game never breaks the rules */
    pong_new_game(&g, 99);
    int bad = 0, games = 0;
    unsigned r = 12345;
    for (int i = 0; i < 400000; i++) {
        r = r * 1103515245u + 12345u;
        if (i % 7 == 0) { r = r * 1103515245u + 12345u; if ((r >> 16) % 5 == 0) pong_action(&g); }
        double mouse = ((r >> 8) % 400) - 40.0;
        int kd = (int)((r >> 4) % 3) - 1;
        double dt = 0.001 + (double)((r >> 12) % 50) / 1000.0;
        pong_step(&g, dt, mouse, kd);
        if (g.state == PONG_OVER) games++;
        if (g.bx < -10 || g.bx > PONG_W + 10 || g.by < 0 || g.by > PONG_H) bad++;
        if (g.player_y < PONG_PADDLE_H / 2.0 - 1e-9 || g.player_y > PONG_H - PONG_PADDLE_H / 2.0 + 1e-9) bad++;
        if (g.ai_y < PONG_PADDLE_H / 2.0 - 1e-9 || g.ai_y > PONG_H - PONG_PADDLE_H / 2.0 + 1e-9) bad++;
        if (hypot(g.vx, g.vy) > PONG_SPEED_MAX + 1e-6) bad++;
        if (g.score_player > PONG_WIN_SCORE || g.score_ai > PONG_WIN_SCORE) bad++;
        if (isnan(g.bx) || isnan(g.by)) bad++;
    }
    CHECK(bad == 0, "400000 random steps keep the ball, paddles, speeds and scores in bounds");
    CHECK(games > 0, "the random game reached game over at least once");
}

int main(void) {
    test_calculator();
    test_pong();
    printf(failures ? "FAILED %d of %d\n" : "app logic ok (%d checks)\n", failures ? failures : checks, checks);
    return failures != 0;
}
