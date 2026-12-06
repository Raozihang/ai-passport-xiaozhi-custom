#include "services/minigames.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// 10 款小游戏的服务层规则测试:开局/按键/推进/结束/最高分,不依赖 LVGL。
static mg_game_t g;

static void begin(mg_id_t id) {
    mg_init(&g, id, 0, 0x12345678u);
    assert(g.mode == MG_READY && g.id == id && g.score == 0);
    mg_key(&g, MG_KEY_OK);
    assert(g.mode == MG_RUNNING);
}

static void test_tetris(void) {
    begin(MG_TETRIS);
    int y = g.u.tetris.y;
    for (unsigned i = 0; i < 25; ++i) mg_step(&g);
    assert(g.u.tetris.y > y);  // 500ms 后重力下落一格
    mg_key(&g, MG_KEY_UP);
    mg_key(&g, MG_KEY_LEFT);
    mg_key(&g, MG_KEY_RIGHT);
    mg_key(&g, MG_KEY_DOWN);
    mg_key(&g, MG_KEY_OK);     // 暂停
    assert(g.mode == MG_PAUSED);
    mg_key(&g, MG_KEY_OK);
    assert(g.mode == MG_RUNNING);
    for (unsigned i = 0; i < 4000 && g.mode == MG_RUNNING; ++i) mg_step(&g);
    assert(g.mode == MG_OVER);  // 堆到顶
}

static void test_breakout(void) {
    begin(MG_BREAKOUT);
    unsigned bricks = __builtin_popcount(g.u.brk.bricks);
    assert(bricks == 24);
    g.u.brk.by = 240;
    g.u.brk.vy = 2;
    for (unsigned i = 0; i < 5 && g.mode == MG_RUNNING; ++i) mg_step(&g);
    assert(g.mode == MG_OVER);  // 漏球结束
    begin(MG_BREAKOUT);
    int16_t px = g.u.brk.px;
    mg_key(&g, MG_KEY_LEFT);
    assert(g.u.brk.px < px);
    mg_key(&g, MG_KEY_RIGHT);
    mg_key(&g, MG_KEY_RIGHT);
    assert(g.u.brk.px > px);
    g.u.brk.bricks = 1u;
    g.u.brk.bx = 20;
    g.u.brk.by = 12;
    g.u.brk.vx = 0;
    g.u.brk.vy = -3;
    for (unsigned i = 0; i < 6 && g.mode == MG_RUNNING; ++i) mg_step(&g);
    assert(g.u.brk.bricks == 0);
}

static void test_mines(void) {
    begin(MG_MINES);
    mg_key(&g, MG_KEY_OK);  // 第一下安全
    assert(g.mode == MG_RUNNING && g.aux > 0);
    unsigned mines = 0;
    for (unsigned i = 0; i < MG_CELLS; ++i) if (g.u.mine.cell[i] & 1) ++mines;
    assert(mines == 10);
    g.cursor = 8;
    mg_key(&g, MG_KEY_UP_HOLD);
    assert(g.u.mine.cell[8] & 4);  // 插旗
    mg_key(&g, MG_KEY_UP_HOLD);
    assert(!(g.u.mine.cell[8] & 4));
    unsigned mine = 0;
    for (unsigned i = 0; i < MG_CELLS; ++i) if (g.u.mine.cell[i] & 1) { mine = i; break; }
    g.cursor = (uint8_t)mine;
    mg_key(&g, MG_KEY_OK);
    assert(g.mode == MG_OVER);
}

static void test_gomoku(void) {
    begin(MG_GOMOKU);
    g.cursor = 40;
    mg_key(&g, MG_KEY_OK);
    unsigned stones = 0;
    for (unsigned i = 0; i < MG_CELLS; ++i) if (g.u.gmk.b[i]) ++stones;
    assert(stones == 2);  // 人一步 + 机一步
    begin(MG_GOMOKU);     // 造 4 连直接取胜
    for (unsigned i = 0; i < 4; ++i) g.u.gmk.b[i] = 1;
    g.cursor = 4;
    mg_key(&g, MG_KEY_OK);
    assert(g.mode == MG_OVER && g.score == 100 && g.best == 100);
}

static void test_memory(void) {
    begin(MG_MEMORY);
    unsigned a = 0, b = 1;
    for (unsigned i = 0; i < 16; ++i)
        for (unsigned j = i + 1; j < 16; ++j)
            if ((g.u.mem.card[i] & 15) == (g.u.mem.card[j] & 15)) { a = i; b = j; }
    g.cursor = (uint8_t)a;
    mg_key(&g, MG_KEY_OK);
    assert(g.aux == a && (g.u.mem.card[a] & 0x40));
    g.cursor = (uint8_t)b;
    mg_key(&g, MG_KEY_OK);
    assert(g.aux2 == 1 && g.score == 10 && g.aux == 0xFF);
    unsigned x = 0, y = 1;
    for (unsigned i = 0; i < 16; ++i)
        for (unsigned j = i + 1; j < 16; ++j)
            if (!(g.u.mem.card[i] & 0xC0) && !(g.u.mem.card[j] & 0xC0) &&
                (g.u.mem.card[i] & 15) != (g.u.mem.card[j] & 15)) { x = i; y = j; }
    g.cursor = (uint8_t)x; mg_key(&g, MG_KEY_OK);
    g.cursor = (uint8_t)y; mg_key(&g, MG_KEY_OK);
    assert(g.u.mem.hide == y);
    for (unsigned i = 0; i < 30; ++i) mg_step(&g);
    assert(g.u.mem.hide == 0xFF && !(g.u.mem.card[x] & 0x40) && !(g.u.mem.card[y] & 0x40));
}

static void test_whack(void) {
    begin(MG_WHACK);
    for (unsigned i = 0; i < 40; ++i) mg_step(&g);
    g.u.whack.mole = g.cursor;
    mg_key(&g, MG_KEY_OK);
    assert(g.score == 1);
    g.u.whack.left = 20;
    mg_step(&g);
    assert(g.mode == MG_OVER && g.best == 1);
}

static void test_shooter(void) {
    begin(MG_SHOOTER);
    mg_key(&g, MG_KEY_OK);  // 开火
    assert(g.u.ship.buy[0] >= 0);
    g.u.ship.ex[0] = 100;
    g.u.ship.ey[0] = 190;
    mg_step(&g);
    assert(g.u.ship.ey[0] < 0 && g.score == 10);
    int16_t px = g.u.ship.px;
    mg_key(&g, MG_KEY_LEFT);
    assert(g.u.ship.px < px);
    g.u.ship.ey[1] = 221;
    mg_step(&g);
    assert(g.mode == MG_OVER);
}

static void test_sokoban(void) {
    begin(MG_SOKOBAN);
    assert(g.u.soko.b[31] & 8);            // 玩家在 (4,3)
    mg_key(&g, MG_KEY_UP);                 // 推箱子到目标
    assert(g.aux == 1 && g.score == 20);   // 过关进入第 2 关
    mg_key(&g, MG_KEY_OK);                 // 重来本关
    assert(g.aux == 1);
    for (unsigned i = 0; i < MG_SOKO_LEVELS; ++i) {
        g.aux = (uint8_t)i;
        g.cursor = 0;
        mg_key(&g, MG_KEY_OK);
        unsigned bytes = 0;
        for (unsigned c = 0; c < MG_SOKO_CELLS; ++c) if (g.u.soko.b[c]) ++bytes;
        assert(bytes > 14);
    }
}

static void test_puzzle(void) {
    begin(MG_PUZZLE);
    for (unsigned i = 0; i < 8; ++i) g.u.puz.t[i] = (uint8_t)(i + 1);
    g.u.puz.t[8] = 0;
    g.u.puz.t[8] = 8;  // 空位挪到 7:再把 8 换过去即复原
    g.u.puz.t[7] = 0;
    g.u.puz.moves = 0;
    g.cursor = 8;
    mg_key(&g, MG_KEY_OK);
    assert(g.mode == MG_OVER && g.score == 89);
}

static void test_tictactoe(void) {
    begin(MG_TICTACTOE);
    g.cursor = 4;
    mg_key(&g, MG_KEY_OK);  // 人走中间,AI 应对
    unsigned mine = 0, ai = 0;
    for (unsigned i = 0; i < 9; ++i) {
        if (g.u.ttt.b[i] == 1) ++mine;
        if (g.u.ttt.b[i] == 2) ++ai;
    }
    assert(mine == 1 && ai == 1);
    begin(MG_TICTACTOE);   // 人造两连,AI 必须去堵;这里人直接补成三连
    g.u.ttt.b[0] = 1;
    g.u.ttt.b[1] = 1;
    g.cursor = 2;
    mg_key(&g, MG_KEY_OK);
    assert(g.mode == MG_OVER && g.score == 100);
}

static void test_common(void) {
    mg_init(&g, MG_GOMOKU, 77, 1);
    assert(g.mode == MG_READY && g.best == 77);
    mg_key(&g, MG_KEY_BACK);
    assert(g.mode == MG_EXIT);
    mg_init(&g, MG_MINES, 5, 2);
    mg_key(&g, MG_KEY_OK);
    mg_key(&g, MG_KEY_OK);  // 重复确定不越界
    for (unsigned id = 0; id < MG_COUNT; ++id) {
        mg_init(&g, (mg_id_t)id, 10, 99);
        mg_key(&g, MG_KEY_OK);
        for (unsigned i = 0; i < 30; ++i) mg_step(&g);
        assert(g.mode != MG_EXIT);
        mg_key(&g, MG_KEY_BACK);
        assert(g.mode == MG_EXIT);
    }
}

int main(void) {
    test_tetris();
    test_breakout();
    test_mines();
    test_gomoku();
    test_memory();
    test_whack();
    test_shooter();
    test_sokoban();
    test_puzzle();
    test_tictactoe();
    test_common();
    puts("minigames: all 10 games passed");
    return 0;
}
