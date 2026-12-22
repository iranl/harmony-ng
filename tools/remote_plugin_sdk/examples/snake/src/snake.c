/* Snake: the example app of remote plugins (docs/REMOTE_PLUGINS.md). The D-pad steers, OK
 * pauses or starts again, Back leaves (the app takes it: a first Back pauses, a second leaves).
 * The best score is kept in the app's data folder. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hng_app.h"

#define CELL 12
#define COLS (HNG_SCREEN_W / CELL)          /* 20 */
#define ROWS ((HNG_SCREEN_H - 32) / CELL)   /* 24, under a 32-pixel score bar */
#define TOP 32
#define MAXLEN (COLS * ROWS)

static struct { int x, y; } body[MAXLEN];
static int len, dir, next_dir, fx, fy, score, best;
static bool dead, paused;
static unsigned rng = 12345;

static unsigned rnd(void) {
    rng = rng * 1103515245u + 12345u;
    return rng >> 16;
}

static bool on_snake(int x, int y) {
    for (int i = 0; i < len; i++)
        if (body[i].x == x && body[i].y == y) return true;
    return false;
}

static void place_food(void) {
    do {
        fx = (int)(rnd() % COLS);
        fy = (int)(rnd() % ROWS);
    } while (on_snake(fx, fy));
}

static void reset(void) {
    len = 4;
    for (int i = 0; i < len; i++) {
        body[i].x = COLS / 2 - i;
        body[i].y = ROWS / 2;
    }
    dir = next_dir = 1; /* 0 up, 1 right, 2 down, 3 left */
    score = 0;
    dead = paused = false;
    place_food();
}

static void load_best(const char *dir_path) {
    char p[160];
    snprintf(p, sizeof(p), "%s/best", dir_path ? dir_path : ".");
    FILE *f = fopen(p, "r");
    if (f) {
        if (fscanf(f, "%d", &best) != 1) best = 0;
        fclose(f);
    }
}

static void save_best(const char *dir_path) {
    char p[160];
    snprintf(p, sizeof(p), "%s/best", dir_path ? dir_path : ".");
    FILE *f = fopen(p, "w");
    if (f) {
        fprintf(f, "%d\n", best);
        fclose(f);
    }
}

static void step(const char *data_dir) {
    static const int dx[4] = { 0, 1, 0, -1 }, dy[4] = { -1, 0, 1, 0 };
    dir = next_dir;
    int nx = body[0].x + dx[dir], ny = body[0].y + dy[dir];
    if (nx < 0 || ny < 0 || nx >= COLS || ny >= ROWS || on_snake(nx, ny)) {
        dead = true;
        if (score > best) {
            best = score;
            save_best(data_dir);
        }
        return;
    }
    bool eat = nx == fx && ny == fy;
    if (eat && len < MAXLEN) len++;
    memmove(&body[1], &body[0], sizeof(body[0]) * (size_t)(len - 1));
    body[0].x = nx;
    body[0].y = ny;
    if (eat) {
        score++;
        place_food();
    }
}

/* 3x5 digits, one row of 3 bits each */
static const uint8_t DIGITS[10][5] = {
    { 7, 5, 5, 5, 7 }, { 2, 6, 2, 2, 7 }, { 7, 1, 7, 4, 7 }, { 7, 1, 7, 1, 7 }, { 5, 5, 7, 1, 1 },
    { 7, 4, 7, 1, 7 }, { 7, 4, 7, 5, 7 }, { 7, 1, 1, 1, 1 }, { 7, 5, 7, 5, 7 }, { 7, 5, 7, 1, 7 },
};

static int draw_number(uint16_t *px, int x, int y, int n, uint16_t c) {
    char s[12];
    snprintf(s, sizeof(s), "%d", n);
    for (const char *d = s; *d; d++) {
        for (int r = 0; r < 5; r++)
            for (int b = 0; b < 3; b++)
                if (DIGITS[*d - '0'][r] & (4 >> b)) hng_fill(px, x + b * 4, y + r * 4, 4, 4, c);
        x += 16;
    }
    return x;
}

static void draw(uint16_t *px) {
    const uint16_t bg = HNG_RGB(16, 20, 28), bar = HNG_RGB(32, 40, 56), snake = HNG_RGB(80, 220, 120),
                   head = HNG_RGB(160, 255, 180), food = HNG_RGB(250, 90, 80), text = HNG_RGB(230, 230, 230),
                   dim = HNG_RGB(120, 130, 150);
    hng_fill(px, 0, 0, HNG_SCREEN_W, TOP, bar);
    hng_fill(px, 0, TOP, HNG_SCREEN_W, HNG_SCREEN_H - TOP, bg);
    draw_number(px, 8, 6, score, text);
    draw_number(px, HNG_SCREEN_W - 8 - 16 * (best >= 100 ? 3 : best >= 10 ? 2 : 1), 6, best, dim);
    hng_fill(px, fx * CELL + 2, TOP + fy * CELL + 2, CELL - 4, CELL - 4, food);
    for (int i = len - 1; i >= 0; i--)
        hng_fill(px, body[i].x * CELL + 1, TOP + body[i].y * CELL + 1, CELL - 2, CELL - 2, i ? snake : head);
    if (dead || paused) {
        /* a bar across the middle: two bars for paused, a cross for game over */
        hng_fill(px, 40, 140, 160, 60, bar);
        if (paused) {
            hng_fill(px, 104, 152, 10, 36, text);
            hng_fill(px, 126, 152, 10, 36, text);
        } else {
            for (int i = 0; i < 36; i++) {
                hng_fill(px, 102 + i, 152 + i, 4, 4, food);
                hng_fill(px, 138 - i, 152 + i, 4, 4, food);
            }
        }
    }
}

int main(int argc, char **argv) {
    if (hng_check(argc, argv)) return 0;
    hng_app_t app;
    if (hng_open(&app) != 0) return 1;
    rng ^= (unsigned)hng_now_ms();
    load_best(app.data_dir);
    reset();
    uint64_t next_step = hng_now_ms();
    bool dirty = true;
    for (;;) {
        int wait = (int)(next_step > hng_now_ms() ? next_step - hng_now_ms() : 0);
        hng_event_t ev;
        int r = hng_poll(&app, &ev, wait > 40 ? 40 : wait);
        if (r < 0 || ev.type == HNG_EV_STOP) break;
        if (ev.type == HNG_EV_PAUSE) paused = true;
        if (ev.type == HNG_EV_RESUME) dirty = true;
        if (ev.type == HNG_EV_KEY && ev.action != HNG_KEY_RELEASE) {
            switch (ev.code) {
                case 103: if (dir != 2) next_dir = 0; break;
                case 106: if (dir != 3) next_dir = 1; break;
                case 108: if (dir != 0) next_dir = 2; break;
                case 105: if (dir != 1) next_dir = 3; break;
                case 28: case 352:
                    if (ev.action == HNG_KEY_PRESS) {
                        if (dead) reset();
                        else paused = !paused;
                    }
                    break;
                case 158: case 174:
                    if (ev.action != HNG_KEY_PRESS) break;
                    if (!paused && !dead) paused = true;
                    else goto out;
                    break;
                default: break;
            }
            dirty = true;
        }
        if (hng_now_ms() >= next_step) {
            next_step = hng_now_ms() + (uint64_t)(160 - (score < 20 ? score * 4 : 80));
            if (!dead && !paused) {
                step(app.data_dir);
                dirty = true;
            }
        }
        uint16_t *px = dirty ? hng_canvas(&app) : NULL;
        if (px) {
            draw(px);
            hng_present(&app);
            dirty = false;
        }
    }
out:
    hng_close(&app);
    return 0;
}
