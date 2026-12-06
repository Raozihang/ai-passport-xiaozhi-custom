// 贪吃蛇 / 2048 纯逻辑 host 测试(无 LVGL)。覆盖移动、合并、计分、暂停、
// 结束、最高分、重开、确定性随机与棋盘吃满等边界。
#include "services/game2048.h"
#include "services/snake.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool snake_has(const snake_t *g, unsigned cell) {
    for (unsigned i = 0; i < g->length; ++i) if (g->body[i] == cell) return true;
    return false;
}
static void test_snake_setup_and_pause(void) {
    snake_t g;
    snake_init(&g, 12, 7);
    assert(g.mode == SNAKE_READY && g.length == SNAKE_START_LENGTH && g.score == 0 && g.best == 12);
    assert(g.dir == SNAKE_RIGHT && g.period_ms == SNAKE_START_MS);
    unsigned head = SNAKE_GRID / 2 * SNAKE_GRID + SNAKE_GRID / 2;
    assert(g.body[0] == head && g.body[1] == head - 1 && g.body[2] == head - 2);
    assert(g.food < SNAKE_CELLS && !snake_has(&g, g.food));
    // 开始前方向键不改变状态;反向输入被忽略。
    snake_key(&g, SNAKE_KEY_LEFT); assert(g.dir == SNAKE_RIGHT);
    assert(g.mode == SNAKE_READY);
    uint8_t before = g.body[0];
    snake_step(&g);
    assert(g.mode == SNAKE_READY && g.body[0] == before);
    snake_key(&g, SNAKE_KEY_OK);
    assert(g.mode == SNAKE_RUNNING && g.length == SNAKE_START_LENGTH && g.score == 0);
    snake_key(&g, SNAKE_KEY_LEFT); assert(g.dir == SNAKE_RIGHT);  // 180° 反向被忽略
    snake_key(&g, SNAKE_KEY_UP); assert(g.dir == SNAKE_UP);
    snake_key(&g, SNAKE_KEY_OK);
    assert(g.mode == SNAKE_PAUSED);
    snake_t frozen = g;
    for (unsigned i = 0; i < 500; ++i) snake_step(&g);
    assert(memcmp(&g, &frozen, sizeof g) == 0);  // 暂停不前进、不计分、不改随机数
    snake_key(&g, SNAKE_KEY_OK);
    assert(g.mode == SNAKE_RUNNING);
    snake_key(&g, SNAKE_KEY_RIGHT); assert(g.dir == SNAKE_RIGHT);
    snake_key(&g, SNAKE_KEY_LEFT);  // 立即反向被忽略
    assert(g.dir == SNAKE_RIGHT);
    snake_key(&g, SNAKE_KEY_BACK);
    assert(g.mode == SNAKE_EXIT);
    snake_key(&g, SNAKE_KEY_OK);
    assert(g.mode == SNAKE_EXIT);  // 退出后不再响应
}
static void test_snake_growth_score_speed(void) {
    snake_t g;
    snake_init(&g, 3, 99);
    snake_key(&g, SNAKE_KEY_OK);
    g.body[0] = 0; g.dir = SNAKE_RIGHT; g.length = 1; g.food = 1; g.score = 0;
    snake_step(&g);
    assert(g.mode == SNAKE_RUNNING && g.score == 1 && g.length == 2 && g.body[0] == 1);
    assert(g.period_ms == SNAKE_START_MS);
    // 每吃 SNAKE_SPEEDUP_EVERY 个食物加快 SNAKE_SPEEDUP_MS,且不低于下限。
    g.score = SNAKE_SPEEDUP_EVERY - 1;
    g.body[0] = 2; g.dir = SNAKE_RIGHT; g.food = 3;
    snake_step(&g);
    assert(g.score == SNAKE_SPEEDUP_EVERY);
    assert(g.period_ms == SNAKE_START_MS - SNAKE_SPEEDUP_MS);
    g.period_ms = SNAKE_MIN_MS + 1;
    g.score = SNAKE_SPEEDUP_EVERY - 1;
    g.body[0] = 4; g.dir = SNAKE_RIGHT; g.food = 5;
    snake_step(&g);
    assert(g.period_ms == SNAKE_MIN_MS);
}
static void test_snake_wall_self_tail(void) {
    snake_t g;
    snake_init(&g, 0, 1);
    snake_key(&g, SNAKE_KEY_OK);
    for (unsigned i = 0; i < SNAKE_GRID / 2 - 1; ++i) {
        snake_step(&g);
        assert(g.mode == SNAKE_RUNNING);
    }
    snake_step(&g);  // 撞右墙
    assert(g.mode == SNAKE_OVER);
    snake_key(&g, SNAKE_KEY_OK);
    assert(g.mode == SNAKE_RUNNING && g.score == 0 && g.length == SNAKE_START_LENGTH);
    // 撞到自己:下一格正好是 body[1]。
    g.body[0] = 5 * SNAKE_GRID + 5;
    g.body[1] = 5 * SNAKE_GRID + 6;
    g.body[2] = 5 * SNAKE_GRID + 4;
    g.length = 3; g.dir = SNAKE_RIGHT; g.food = 0;
    snake_step(&g);
    assert(g.mode == SNAKE_OVER);
    // 不吃食物时允许进入当前尾巴格(尾巴同帧移走)。
    snake_init(&g, 0, 2);
    snake_key(&g, SNAKE_KEY_OK);
    g.body[0] = 5 * SNAKE_GRID + 5;
    g.body[1] = 5 * SNAKE_GRID + 4;
    g.body[2] = 5 * SNAKE_GRID + 6;
    g.length = 3; g.dir = SNAKE_RIGHT; g.food = 0;
    snake_step(&g);
    assert(g.mode == SNAKE_RUNNING && g.body[0] == 5 * SNAKE_GRID + 6);
}
static void test_snake_best_full_board_and_random(void) {
    snake_t g;
    snake_init(&g, 3, 5);
    snake_key(&g, SNAKE_KEY_OK);
    g.body[0] = 6;  // 第一行,向上一步即撞墙
    g.dir = SNAKE_UP;
    g.score = 9;
    snake_step(&g);
    assert(g.mode == SNAKE_OVER && g.best == 9);
    // 吃满整块棋盘:144 格全部有蛇身,最后一次进食结束本局。
    snake_init(&g, 0, 6);
    snake_key(&g, SNAKE_KEY_OK);
    for (unsigned i = 0; i < SNAKE_CELLS - 1; ++i) g.body[i] = (uint8_t)(i == 0 ? 142 : i - 1);
    g.length = SNAKE_CELLS - 1;
    g.body[0] = 142;  // (11,10),向右一格是 143
    g.dir = SNAKE_RIGHT;
    g.food = 143;
    g.score = 10;
    snake_step(&g);
    assert(g.mode == SNAKE_OVER && g.length == SNAKE_CELLS && g.score == 11 && g.best == 11);
    // 同种子可复现;运行中食物永远落在空格上。
    snake_t a, b;
    snake_init(&a, 0, 12345);
    snake_init(&b, 0, 12345);
    assert(memcmp(&a, &b, sizeof a) == 0);
    for (unsigned run = 0; run < 64; ++run) {
        snake_t game;
        snake_init(&game, 0, run + 1);
        snake_key(&game, SNAKE_KEY_OK);
        for (unsigned step = 0; step < 400 && game.mode == SNAKE_RUNNING; ++step) {
            if (game.food != game.body[0] + 1)
                snake_key(&game, step % 2 ? SNAKE_KEY_UP : SNAKE_KEY_DOWN);
            if (game.body[0] % SNAKE_GRID == SNAKE_GRID - 1)
                snake_key(&game, SNAKE_KEY_UP);
            if (game.body[0] / SNAKE_GRID == 0)
                snake_key(&game, SNAKE_KEY_DOWN);
            snake_step(&game);
            if (game.mode == SNAKE_RUNNING)
                assert(game.food == SNAKE_CELLS || !snake_has(&game, game.food));
            assert(game.length <= SNAKE_CELLS);
        }
    }
}
static unsigned tile_count(const game2048_t *g) {
    unsigned count = 0;
    for (unsigned i = 0; i < G2048_CELLS; ++i) count += g->board[i] != 0;
    return count;
}
static void test_2048_init_and_moves(void) {
    game2048_t g;
    game2048_init(&g, 512, 8);
    assert(g.mode == G2048_RUNNING && g.score == 0 && g.best == 512);
    assert(tile_count(&g) == 2);
    for (unsigned i = 0; i < G2048_CELLS; ++i)
        assert(g.board[i] == 0 || g.board[i] == 2 || g.board[i] == 4);
    game2048_t copy;
    game2048_init(&copy, 512, 8);
    assert(memcmp(&g, &copy, sizeof g) == 0);
    // 向左合并一行 [2 2 4 4] -> [4 8 0 0],得分 12,并生成一个新方块。
    memset(g.board, 0, sizeof g.board);
    g.board[0] = 2; g.board[1] = 2; g.board[2] = 4; g.board[3] = 4;
    assert(game2048_move(&g, G2048_LEFT));
    assert(g.board[0] == 4 && g.board[1] == 8);
    assert(g.score == 12 && tile_count(&g) == 3);  // 两个合并块 + 一个新方块
    // 一次移动里同一个方块只合并一次:[2 2 2 2] -> [4 4 0 0]。
    game2048_t once;
    game2048_init(&once, 0, 3);
    memset(once.board, 0, sizeof once.board);
    for (unsigned i = 0; i < 4; ++i) once.board[i] = 2;
    assert(game2048_move(&once, G2048_LEFT));
    assert(once.board[0] == 4 && once.board[1] == 4);
    assert(once.score == 8 && tile_count(&once) == 3);
    // 已经贴边且无可合并时不算一局操作,也不生成新方块。
    game2048_t still;
    game2048_init(&still, 0, 4);
    memset(still.board, 0, sizeof still.board);
    for (unsigned row = 0; row < 4; ++row)
        for (unsigned col = 0; col < 4; ++col) still.board[row * 4 + col] = (col & 1) ? 4 : 2;
    still.score = 0;
    game2048_t unchanged = still;
    assert(!game2048_move(&still, G2048_LEFT));
    assert(memcmp(&still, &unchanged, sizeof still) == 0);
    // 上下移动与计分。
    game2048_t up;
    game2048_init(&up, 0, 5);
    memset(up.board, 0, sizeof up.board);
    up.board[0] = 2; up.board[4] = 2;
    assert(game2048_move(&up, G2048_UP));
    assert(up.board[0] == 4 && up.score == 4);
    game2048_t down;
    game2048_init(&down, 0, 6);
    memset(down.board, 0, sizeof down.board);
    down.board[0] = 2; down.board[4] = 2;
    assert(game2048_move(&down, G2048_DOWN));
    assert(down.board[12] == 4 && down.score == 4);
}
static void test_2048_game_over_restart_exit(void) {
    // 唯一可合并的一行;合并后无论生成 2 还是 4 棋盘都会无路可走。
    static const uint32_t over_board[G2048_CELLS] = {
        2, 2, 8, 16,
        8, 16, 32, 64,
        16, 32, 64, 8,
        32, 64, 8, 16,
    };
    game2048_t g;
    game2048_init(&g, 40, 11);
    memcpy(g.board, over_board, sizeof over_board);
    g.score = 0;
    assert(game2048_can_move(&g));
    assert(game2048_move(&g, G2048_LEFT));
    assert(g.score == 4);
    assert(g.mode == G2048_OVER && g.best == 40);
    assert(tile_count(&g) == G2048_CELLS);
    assert(!game2048_can_move(&g));
    assert(!game2048_move(&g, G2048_UP));  // 结束态不再移动
    // 重开:分数清零、两个新方块,历史最高分保留。
    game2048_key(&g, G2048_KEY_OK);
    assert(g.mode == G2048_RUNNING && g.score == 0 && g.best == 40 && tile_count(&g) == 2);
    // 结束时的最高分只升不降。
    memcpy(g.board, over_board, sizeof over_board);
    g.score = 0;
    assert(game2048_move(&g, G2048_LEFT));
    assert(g.mode == G2048_OVER && g.best == 40);
    game2048_key(&g, G2048_KEY_OK);
    game2048_key(&g, G2048_KEY_BACK);
    assert(g.mode == G2048_EXIT);
    game2048_key(&g, G2048_KEY_OK);
    assert(g.mode == G2048_EXIT);
    // 满盘但还有相邻同值时仍可继续。
    memset(g.board, 0, sizeof g.board);
    for (unsigned i = 0; i < G2048_CELLS; ++i) {
        unsigned row = i / G2048_SIZE, col = i % G2048_SIZE;
        g.board[i] = ((row + col) & 1) ? 4 : 2;  // 棋盘格:相邻都不同
    }
    assert(!game2048_can_move(&g));
    g.board[0] = 4;
    assert(game2048_can_move(&g));
    memset(g.board, 0, sizeof g.board);
    assert(game2048_can_move(&g));
}
int main(void) {
    test_snake_setup_and_pause();
    test_snake_growth_score_speed();
    test_snake_wall_self_tail();
    test_snake_best_full_board_and_random();
    test_2048_init_and_moves();
    test_2048_game_over_restart_exit();
    puts("games: snake growth/pause/collision/full-board and 2048 merge/score/over/restart passed");
    return 0;
}
