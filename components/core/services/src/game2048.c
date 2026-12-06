#include "services/game2048.h"
#include <string.h>

static uint32_t random_value(game2048_t *game) {
    game->rng = game->rng * 1664525u + 1013904223u;
    return game->rng >> 16;
}
static void spawn_tile(game2048_t *game) {
    unsigned empty = 0;
    for (unsigned i = 0; i < G2048_CELLS; ++i)
        if (!game->board[i]) ++empty;
    if (!empty) return;
    unsigned pick = (unsigned)(random_value(game) % empty);
    uint32_t value = random_value(game) % 10 == 0 ? 4 : 2;
    for (unsigned i = 0; i < G2048_CELLS; ++i)
        if (!game->board[i] && pick-- == 0) { game->board[i] = value; return; }
}
void game2048_init(game2048_t *game, uint32_t best, uint32_t seed) {
    memset(game, 0, sizeof(*game));
    game->mode = G2048_RUNNING;
    game->best = best;
    game->rng = seed ? seed : 0x9E3779B9u;
    spawn_tile(game);
    spawn_tile(game);
}
bool game2048_can_move(const game2048_t *game) {
    for (unsigned i = 0; i < G2048_CELLS; ++i) {
        uint32_t value = game->board[i];
        if (!value) return true;
        unsigned row = i / G2048_SIZE, col = i % G2048_SIZE;
        if (col + 1 < G2048_SIZE && game->board[i + 1] == value) return true;
        if (row + 1 < G2048_SIZE && game->board[i + G2048_SIZE] == value) return true;
    }
    return false;
}
// slot 0 是移动方向最靠近的那一端;把一条线映射回棋盘下标。
static unsigned line_cell(g2048_dir_t dir, unsigned line, unsigned slot) {
    switch (dir) {
        case G2048_LEFT: return line * G2048_SIZE + slot;
        case G2048_RIGHT: return line * G2048_SIZE + (G2048_SIZE - 1 - slot);
        case G2048_UP: return slot * G2048_SIZE + line;
        default: return (G2048_SIZE - 1 - slot) * G2048_SIZE + line;
    }
}
bool game2048_move(game2048_t *game, g2048_dir_t dir) {
    if (game->mode != G2048_RUNNING) return false;
    bool changed = false;
    for (unsigned line = 0; line < G2048_SIZE; ++line) {
        uint32_t merged[G2048_SIZE] = {0};
        unsigned count = 0;
        bool merge_ready = false;
        for (unsigned slot = 0; slot < G2048_SIZE; ++slot) {
            uint32_t value = game->board[line_cell(dir, line, slot)];
            if (!value) continue;
            if (count && merge_ready && merged[count - 1] == value) {
                merged[count - 1] *= 2;
                game->score += merged[count - 1];
                merge_ready = false;
                changed = true;
            } else {
                merged[count++] = value;
                merge_ready = true;
            }
        }
        for (unsigned slot = 0; slot < G2048_SIZE; ++slot) {
            uint32_t value = slot < count ? merged[slot] : 0;
            unsigned cell = line_cell(dir, line, slot);
            if (game->board[cell] != value) { game->board[cell] = value; changed = true; }
        }
    }
    if (!changed) return false;
    spawn_tile(game);
    if (!game2048_can_move(game)) {
        game->mode = G2048_OVER;
        if (game->score > game->best) game->best = game->score;
    }
    return true;
}
void game2048_key(game2048_t *game, g2048_key_t key) {
    if (game->mode == G2048_EXIT) return;
    if (key == G2048_KEY_BACK) { game->mode = G2048_EXIT; return; }
    if (key == G2048_KEY_OK) {  // 任意时刻重开;历史最高分保留。
        game2048_init(game, game->best, game->rng ^ 0xA5A5A5A5u);
        return;
    }
    if (game->mode != G2048_RUNNING) return;
    switch (key) {
        case G2048_KEY_UP: (void)game2048_move(game, G2048_UP); break;
        case G2048_KEY_DOWN: (void)game2048_move(game, G2048_DOWN); break;
        case G2048_KEY_LEFT: (void)game2048_move(game, G2048_LEFT); break;
        case G2048_KEY_RIGHT: (void)game2048_move(game, G2048_RIGHT); break;
        default: break;
    }
}
