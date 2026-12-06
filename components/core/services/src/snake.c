#include "services/snake.h"
#include <string.h>

static uint32_t random_value(snake_t *game) {
    // 与仓库既有小游戏一致的 LCG:只依赖种子,host 可复现。
    game->rng = game->rng * 1664525u + 1013904223u;
    return game->rng >> 16;
}
static void spawn_food(snake_t *game) {
    unsigned free_cells = SNAKE_CELLS - game->length;
    if (!free_cells) { game->food = SNAKE_CELLS; return; }
    unsigned pick = (unsigned)(random_value(game) % free_cells);
    for (unsigned cell = 0; cell < SNAKE_CELLS; ++cell) {
        bool used = false;
        for (unsigned i = 0; i < game->length; ++i)
            if (game->body[i] == cell) { used = true; break; }
        if (!used && pick-- == 0) { game->food = (uint8_t)cell; return; }
    }
    game->food = SNAKE_CELLS;
}
static void start(snake_t *game) {
    memset(game->body, 0, sizeof(game->body));
    uint8_t head = (uint8_t)(SNAKE_GRID / 2 * SNAKE_GRID + SNAKE_GRID / 2);
    game->body[0] = head;
    game->body[1] = (uint8_t)(head - 1);
    game->body[2] = (uint8_t)(head - 2);
    game->length = SNAKE_START_LENGTH;
    game->dir = SNAKE_RIGHT;
    game->score = 0;
    game->period_ms = SNAKE_START_MS;
    game->mode = SNAKE_RUNNING;
    spawn_food(game);
}
void snake_init(snake_t *game, uint16_t best, uint32_t seed) {
    memset(game, 0, sizeof(*game));
    game->mode = SNAKE_READY;
    game->best = best;
    game->rng = seed ? seed : 0x9E3779B9u;
    start(game);
    game->mode = SNAKE_READY;  // 首屏停在开始提示上,由确定键开始。
}
void snake_key(snake_t *game, snake_key_t key) {
    if (game->mode == SNAKE_EXIT) return;
    if (key == SNAKE_KEY_BACK) { game->mode = SNAKE_EXIT; return; }
    if (game->mode == SNAKE_READY || game->mode == SNAKE_OVER) {
        if (key == SNAKE_KEY_OK) start(game);
        return;
    }
    if (game->mode == SNAKE_PAUSED) {
        if (key == SNAKE_KEY_OK) game->mode = SNAKE_RUNNING;
        return;
    }
    if (key == SNAKE_KEY_OK) { game->mode = SNAKE_PAUSED; return; }
    snake_dir_t dir;
    switch (key) {
        case SNAKE_KEY_UP: dir = SNAKE_UP; break;
        case SNAKE_KEY_DOWN: dir = SNAKE_DOWN; break;
        case SNAKE_KEY_LEFT: dir = SNAKE_LEFT; break;
        case SNAKE_KEY_RIGHT: dir = SNAKE_RIGHT; break;
        default: return;
    }
    bool opposite = (dir == SNAKE_UP && game->dir == SNAKE_DOWN) ||
                    (dir == SNAKE_DOWN && game->dir == SNAKE_UP) ||
                    (dir == SNAKE_LEFT && game->dir == SNAKE_RIGHT) ||
                    (dir == SNAKE_RIGHT && game->dir == SNAKE_LEFT);
    if (!opposite) game->dir = dir;
}
static void finish(snake_t *game) {
    game->mode = SNAKE_OVER;
    if (game->score > game->best) game->best = game->score;
}
void snake_step(snake_t *game) {
    if (game->mode != SNAKE_RUNNING) return;
    int row = game->body[0] / SNAKE_GRID, col = game->body[0] % SNAKE_GRID;
    switch (game->dir) {
        case SNAKE_UP: --row; break;
        case SNAKE_DOWN: ++row; break;
        case SNAKE_LEFT: --col; break;
        default: ++col; break;
    }
    if (row < 0 || row >= SNAKE_GRID || col < 0 || col >= SNAKE_GRID) { finish(game); return; }
    uint8_t next = (uint8_t)(row * SNAKE_GRID + col);
    bool grows = next == game->food;
    // 尾巴这一格在同一帧会移走,所以不吃食物时允许蛇头进入尾巴格。
    unsigned blocked = game->length - (grows ? 0u : 1u);
    for (unsigned i = 0; i < blocked; ++i)
        if (game->body[i] == next) { finish(game); return; }
    memmove(game->body + 1, game->body, game->length);
    if (game->length < SNAKE_CELLS) ++game->length;
    game->body[0] = next;
    if (!grows) return;
    ++game->score;
    if (game->score % SNAKE_SPEEDUP_EVERY == 0 && game->period_ms > SNAKE_MIN_MS) {
        unsigned faster = game->period_ms - SNAKE_SPEEDUP_MS;
        game->period_ms = (uint16_t)(faster < SNAKE_MIN_MS ? SNAKE_MIN_MS : faster);
    }
    if (game->length == SNAKE_CELLS) { finish(game); return; }  // 棋盘吃满:本局结束
    spawn_food(game);
}
