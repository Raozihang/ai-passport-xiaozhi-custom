#include "services/minigames.h"
#include <string.h>

// 10 款小游戏的规则实现。所有随机数来自局内 LCG(文件内唯一随机源),
// host 测试用固定种子即可复现;不依赖 LVGL/FPU/堆分配。
static uint32_t rnd(mg_game_t *g) {
    g->rng = g->rng * 1664525u + 1013904223u;
    return g->rng >> 16;
}
static void over(mg_game_t *g) {
    g->mode = MG_OVER;
    if (g->score > g->best) g->best = g->score;
}

/* ---------------- 俄罗斯方块 ---------------- */
// 每个方块 4 个旋转,格子值 = 4x4 盒内下标(row*4+col)。
static const uint8_t TET_S[7][4][4] = {
    {{4, 5, 6, 7}, {2, 6, 10, 14}, {8, 9, 10, 11}, {1, 5, 9, 13}},      // I
    {{5, 6, 9, 10}, {5, 6, 9, 10}, {5, 6, 9, 10}, {5, 6, 9, 10}},      // O
    {{1, 4, 5, 6}, {1, 5, 6, 9}, {4, 5, 6, 9}, {1, 4, 5, 9}},          // T
    {{1, 2, 4, 5}, {1, 5, 6, 10}, {5, 6, 8, 9}, {1, 4, 5, 8}},         // S
    {{0, 1, 5, 6}, {2, 5, 6, 9}, {4, 5, 9, 10}, {1, 4, 5, 8}},         // Z
    {{0, 4, 5, 6}, {1, 5, 6, 9}, {4, 5, 6, 10}, {1, 4, 5, 9}},         // J
    {{2, 4, 5, 6}, {1, 5, 9, 10}, {4, 5, 6, 8}, {0, 1, 5, 9}},         // L
};
#define TET_B(g, r, c) ((g)->u.tetris.b[(r) * MG_TETRIS_W + (c)])
static bool tet_fit(const mg_game_t *g, int x, int y, int rot) {
    const uint8_t *s = TET_S[g->u.tetris.piece][rot & 3];
    for (unsigned i = 0; i < 4; ++i) {
        int nx = x + (s[i] & 3), ny = y + (s[i] >> 2);
        if (nx < 0 || nx >= MG_TETRIS_W || ny >= MG_TETRIS_H) return false;
        if (ny >= 0 && TET_B(g, ny, nx)) return false;
    }
    return true;
}
static void tet_spawn(mg_game_t *g) {
    g->u.tetris.piece = (uint8_t)(rnd(g) % 7);
    g->u.tetris.rot = 0;
    g->u.tetris.x = 3;
    g->u.tetris.y = 0;
    if (!tet_fit(g, 3, 0, 0)) over(g);
}
static void tet_lock(mg_game_t *g) {
    const uint8_t *s = TET_S[g->u.tetris.piece][g->u.tetris.rot];
    for (unsigned i = 0; i < 4; ++i) {
        int nx = g->u.tetris.x + (s[i] & 3), ny = g->u.tetris.y + (s[i] >> 2);
        if (ny >= 0 && ny < MG_TETRIS_H && nx >= 0 && nx < MG_TETRIS_W)
            TET_B(g, ny, nx) = (uint8_t)(g->u.tetris.piece + 1);
    }
    uint8_t lines = 0;
    int write = MG_TETRIS_H - 1;
    for (int row = MG_TETRIS_H - 1; row >= 0; --row) {
        bool full = true;
        for (int col = 0; col < MG_TETRIS_W; ++col)
            if (!TET_B(g, row, col)) { full = false; break; }
        if (full) { ++lines; continue; }
        if (write != row)
            memmove(g->u.tetris.b + write * MG_TETRIS_W, g->u.tetris.b + row * MG_TETRIS_W, MG_TETRIS_W);
        --write;
    }
    memset(g->u.tetris.b, 0, (size_t)(write + 1) * MG_TETRIS_W);
    g->score = (uint16_t)(g->score + lines * 10);
    tet_spawn(g);
}
static void tet_drop(mg_game_t *g) {
    if (tet_fit(g, g->u.tetris.x, g->u.tetris.y + 1, g->u.tetris.rot)) ++g->u.tetris.y;
    else tet_lock(g);
}
static void tetris_start(mg_game_t *g) {
    memset(g->u.tetris.b, 0, sizeof g->u.tetris.b);
    tet_spawn(g);
}
static void tetris_key(mg_game_t *g, mg_key_t key) {
    switch (key) {
    case MG_KEY_LEFT:
        if (tet_fit(g, g->u.tetris.x - 1, g->u.tetris.y, g->u.tetris.rot)) --g->u.tetris.x;
        break;
    case MG_KEY_RIGHT:
        if (tet_fit(g, g->u.tetris.x + 1, g->u.tetris.y, g->u.tetris.rot)) ++g->u.tetris.x;
        break;
    case MG_KEY_UP: {
        uint8_t rot = (uint8_t)((g->u.tetris.rot + 1) & 3);
        if (tet_fit(g, g->u.tetris.x, g->u.tetris.y, rot)) g->u.tetris.rot = rot;
        break;
    }
    case MG_KEY_DOWN: tet_drop(g); g->acc = 0; break;
    default: break;
    }
}

/* ---------------- 打砖块 ---------------- */
static void brk_start(mg_game_t *g) {
    g->u.brk.bricks = 0xFFFFFFu;
    g->u.brk.bx = 120; g->u.brk.by = 150;
    g->u.brk.vx = 3; g->u.brk.vy = -3;
    g->u.brk.px = 98;
}
static void brk_key(mg_game_t *g, mg_key_t key) {
    if (key == MG_KEY_LEFT && g->u.brk.px > 0) g->u.brk.px = (int16_t)(g->u.brk.px - 14);
    else if (key == MG_KEY_RIGHT && g->u.brk.px < 240 - MG_BRK_PW) g->u.brk.px = (int16_t)(g->u.brk.px + 14);
}
static void brk_step(mg_game_t *g) {
    int16_t bx = (int16_t)(g->u.brk.bx + g->u.brk.vx);
    int16_t by = (int16_t)(g->u.brk.by + g->u.brk.vy);
    if (bx < 4) { bx = 4; g->u.brk.vx = (int8_t)-g->u.brk.vx; }
    if (bx > 236) { bx = 236; g->u.brk.vx = (int8_t)-g->u.brk.vx; }
    if (by < 4) { by = 4; g->u.brk.vy = (int8_t)-g->u.brk.vy; }
    if (by > 236) { over(g); return; }
    unsigned col = (unsigned)((bx - MG_BRK_X0) / MG_BRK_CW), row = (unsigned)((by - MG_BRK_Y0) / MG_BRK_CH);
    if (by >= MG_BRK_Y0 && col < 6 && row < 4) {
        uint32_t bit = 1u << (row * 6 + col);
        if (g->u.brk.bricks & bit) {
            g->u.brk.bricks &= ~bit;
            g->u.brk.vy = (int8_t)-g->u.brk.vy;
            by = (int16_t)(by + g->u.brk.vy);
            g->score = (uint16_t)(g->score + 10);
            if (!g->u.brk.bricks) { over(g); return; }
        }
    }
    if (g->u.brk.vy > 0 && by >= 222 && by <= 232 &&
        bx >= g->u.brk.px && bx <= g->u.brk.px + MG_BRK_PW) {
        by = 220;
        g->u.brk.vy = -3;
    }
    g->u.brk.bx = bx;
    g->u.brk.by = by;
}

/* ---------------- 扫雷 9x9 / 10 雷 ---------------- */
// cell 位:1=雷,2=已翻开,4=已插旗。
static unsigned mine_around(const mg_game_t *g, int r, int c) {
    unsigned n = 0;
    for (int dr = -1; dr <= 1; ++dr)
        for (int dc = -1; dc <= 1; ++dc) {
            int rr = r + dr, cc = c + dc;
            if (rr >= 0 && rr < 9 && cc >= 0 && cc < 9 && (dr || dc) &&
                (g->u.mine.cell[rr * 9 + cc] & 1)) ++n;
        }
    return n;
}
static void mines_start(mg_game_t *g) {
    memset(g->u.mine.cell, 0, sizeof g->u.mine.cell);
    g->cursor = 40;
}
static void mine_seed(mg_game_t *g) {
    for (unsigned placed = 0; placed < 10;) {
        unsigned cell = rnd(g) % MG_CELLS;
        if (cell == g->cursor || (g->u.mine.cell[cell] & 1)) continue;
        g->u.mine.cell[cell] |= 1;
        ++placed;
    }
}
static void mine_flood(mg_game_t *g, unsigned cell) {
    uint8_t stack[MG_CELLS];
    int top = 0;
    g->u.mine.cell[cell] |= 2;
    ++g->aux;
    stack[top++] = (uint8_t)cell;
    while (top) {
        unsigned cur = stack[--top];
        if (mine_around(g, (int)cur / 9, (int)cur % 9)) continue;
        for (int dr = -1; dr <= 1; ++dr)
            for (int dc = -1; dc <= 1; ++dc) {
                int rr = (int)cur / 9 + dr, cc = (int)cur % 9 + dc;
                if (rr < 0 || rr >= 9 || cc < 0 || cc >= 9) continue;
                unsigned n = (unsigned)(rr * 9 + cc);
                if (g->u.mine.cell[n] & 6) continue;
                g->u.mine.cell[n] |= 2;
                ++g->aux;
                if (!(g->u.mine.cell[n] & 1)) stack[top++] = (uint8_t)n;
            }
    }
}
static void mines_key(mg_game_t *g, mg_key_t key) {
    unsigned cell = g->cursor;
    switch (key) {
    case MG_KEY_UP: if (cell >= 9) g->cursor = (uint8_t)(cell - 9); break;
    case MG_KEY_DOWN: if (cell < 72) g->cursor = (uint8_t)(cell + 9); break;
    case MG_KEY_LEFT: if (cell % 9) --g->cursor; break;
    case MG_KEY_RIGHT: if (cell % 9 < 8) ++g->cursor; break;
    case MG_KEY_UP_HOLD:
        if (!(g->u.mine.cell[cell] & 2)) g->u.mine.cell[cell] ^= 4;
        break;
    case MG_KEY_OK:
        if (!g->aux) mine_seed(g);           // 第一下永远安全
        if (g->u.mine.cell[cell] & 6) break; // 已翻开/已插旗
        if (g->u.mine.cell[cell] & 1) {
            for (unsigned i = 0; i < MG_CELLS; ++i)
                if (g->u.mine.cell[i] & 1) g->u.mine.cell[i] |= 2;
            over(g);
            break;
        }
        mine_flood(g, cell);
        g->score = g->aux;
        if (g->aux == MG_CELLS - 10) { g->score = 100; over(g); }
        break;
    default: break;
    }
}

/* ---------------- 五子棋 9x9(人机) ---------------- */
static bool gmk_win(const uint8_t *b, int i, uint8_t who) {
    static const int8_t d[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
    int r = i / 9, c = i % 9;
    for (unsigned k = 0; k < 4; ++k) {
        int n = 1;
        for (int s = -1; s <= 1; s += 2) {
            int rr = r + s * d[k][0], cc = c + s * d[k][1];
            while (rr >= 0 && rr < 9 && cc >= 0 && cc < 9 && b[rr * 9 + cc] == who) {
                ++n;
                rr += s * d[k][0];
                cc += s * d[k][1];
            }
        }
        if (n >= 5) return true;
    }
    return false;
}
static int gmk_spot(const uint8_t *b, int i, uint8_t who) {
    static const int8_t d[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
    int r = i / 9, c = i % 9, total = 0;
    for (unsigned k = 0; k < 4; ++k) {
        int own = 1, open = 0;
        for (int s = -1; s <= 1; s += 2) {
            int rr = r + s * d[k][0], cc = c + s * d[k][1];
            while (rr >= 0 && rr < 9 && cc >= 0 && cc < 9 && b[rr * 9 + cc] == who) {
                ++own;
                rr += s * d[k][0];
                cc += s * d[k][1];
            }
            if (rr >= 0 && rr < 9 && cc >= 0 && cc < 9 && !b[rr * 9 + cc]) ++open;
        }
        total += open ? own * own : 0;
    }
    return total;
}
static unsigned gmk_empty(const uint8_t *b) {
    unsigned n = 0;
    for (unsigned i = 0; i < MG_CELLS; ++i) if (!b[i]) ++n;
    return n;
}
static void gmk_ai(mg_game_t *g) {
    uint8_t *b = g->u.gmk.b;
    int pick = -1;
    for (int i = 0; i < MG_CELLS; ++i) {
        if (b[i]) continue;
        b[i] = 2;
        bool w = gmk_win(b, i, 2);
        b[i] = 0;
        if (w) { pick = i; break; }
    }
    for (int i = 0; i < MG_CELLS && pick < 0; ++i) {
        if (b[i]) continue;
        b[i] = 1;
        bool w = gmk_win(b, i, 1);
        b[i] = 0;
        if (w) pick = i;
    }
    if (pick < 0) {
        int best = -1;
        for (int i = 0; i < MG_CELLS; ++i) {
            if (b[i]) continue;
            int s = gmk_spot(b, i, 1) * 2 + gmk_spot(b, i, 2);
            if (s > best) { best = s; pick = i; }
        }
    }
    if (pick < 0) { g->score = 50; over(g); return; }
    b[pick] = 2;
    if (gmk_win(b, pick, 2)) { g->score = 0; over(g); }
}
static void gomoku_start(mg_game_t *g) {
    memset(g->u.gmk.b, 0, sizeof g->u.gmk.b);
    g->cursor = 40;
}
static void gomoku_key(mg_game_t *g, mg_key_t key) {
    unsigned cell = g->cursor;
    switch (key) {
    case MG_KEY_UP: if (cell >= 9) g->cursor = (uint8_t)(cell - 9); break;
    case MG_KEY_DOWN: if (cell < 72) g->cursor = (uint8_t)(cell + 9); break;
    case MG_KEY_LEFT: if (cell % 9) --g->cursor; break;
    case MG_KEY_RIGHT: if (cell % 9 < 8) ++g->cursor; break;
    case MG_KEY_OK:
        if (g->u.gmk.b[cell]) break;
        g->u.gmk.b[cell] = 1;
        if (gmk_win(g->u.gmk.b, (int)cell, 1)) { g->score = 100; over(g); break; }
        if (!gmk_empty(g->u.gmk.b)) { g->score = 50; over(g); break; }
        gmk_ai(g);
        break;
    default: break;
    }
}

/* ---------------- 记忆翻牌 4x4 ---------------- */
// card 低 4 位是牌面,0x40=已翻开,0x80=已配对。
static void memory_start(mg_game_t *g) {
    for (unsigned i = 0; i < 16; ++i) g->u.mem.card[i] = (uint8_t)(i / 2 + 1);
    for (unsigned i = 15; i > 0; --i) {
        unsigned j = rnd(g) % (i + 1);
        uint8_t t = g->u.mem.card[i];
        g->u.mem.card[i] = g->u.mem.card[j];
        g->u.mem.card[j] = t;
    }
    g->u.mem.hide = 0xFF;
    g->aux = 0xFF;
    g->aux2 = 0;
    g->cursor = 5;
}
static void memory_key(mg_game_t *g, mg_key_t key) {
    unsigned col = g->cursor % 4, row = g->cursor / 4;
    switch (key) {
    case MG_KEY_UP: if (row) g->cursor = (uint8_t)(g->cursor - 4); break;
    case MG_KEY_DOWN: if (row < 3) g->cursor = (uint8_t)(g->cursor + 4); break;
    case MG_KEY_LEFT: if (col) --g->cursor; break;
    case MG_KEY_RIGHT: if (col < 3) ++g->cursor; break;
    case MG_KEY_OK: {
        uint8_t *c = g->u.mem.card;
        unsigned cell = g->cursor;
        if (g->u.mem.hide != 0xFF || (c[cell] & 0xC0)) break;
        if (g->aux == 0xFF) { g->aux = (uint8_t)cell; c[cell] |= 0x40; break; }
        if (g->aux == cell) break;
        c[cell] |= 0x40;
        if ((c[g->aux] & 0x0F) == (c[cell] & 0x0F)) {
            c[g->aux] |= 0x80;
            c[cell] |= 0x80;
            g->aux = 0xFF;
            ++g->aux2;
            g->score = (uint16_t)(g->aux2 * 10);
            if (g->aux2 == 8) { g->score = 100; over(g); }
        } else {
            g->u.mem.hide = (uint8_t)cell;
            g->acc = 0;
        }
        break;
    }
    default: break;
    }
}
static void memory_step(mg_game_t *g) {
    if (g->u.mem.hide == 0xFF) return;
    g->acc = (uint16_t)(g->acc + 20);
    if (g->acc < 520) return;
    g->u.mem.card[g->aux] &= (uint8_t)~0x40;
    g->u.mem.card[g->u.mem.hide] &= (uint8_t)~0x40;
    g->aux = 0xFF;
    g->u.mem.hide = 0xFF;
    g->acc = 0;
}

/* ---------------- 打地鼠 9 洞 ---------------- */
static void whack_start(mg_game_t *g) {
    g->u.whack.mole = 0xFF;
    g->u.whack.left = 30000;
    g->cursor = 4;
}
static void whack_key(mg_game_t *g, mg_key_t key) {
    unsigned col = g->cursor % 3, row = g->cursor / 3;
    switch (key) {
    case MG_KEY_UP: if (row) g->cursor = (uint8_t)(g->cursor - 3); break;
    case MG_KEY_DOWN: if (row < 2) g->cursor = (uint8_t)(g->cursor + 3); break;
    case MG_KEY_LEFT: if (col) --g->cursor; break;
    case MG_KEY_RIGHT: if (col < 2) ++g->cursor; break;
    case MG_KEY_OK:
        if (g->u.whack.mole == g->cursor) {
            ++g->score;
            g->u.whack.mole = 0xFF;
            g->acc = 0;
        }
        break;
    default: break;
    }
}
static void whack_step(mg_game_t *g) {
    if (g->u.whack.left <= 20) { g->u.whack.left = 0; over(g); return; }
    g->u.whack.left = (uint16_t)(g->u.whack.left - 20);
    g->acc = (uint16_t)(g->acc + 20);
    if (g->acc >= 700) {
        g->acc = 0;
        g->u.whack.mole = (uint8_t)(rnd(g) % 9);
    }
}

/* ---------------- 飞机大战 ---------------- */
static void ship_start(mg_game_t *g) {
    g->u.ship.px = 108;
    for (unsigned i = 0; i < 5; ++i) { g->u.ship.ex[i] = -1; g->u.ship.ey[i] = -1; }
    for (unsigned i = 0; i < 3; ++i) { g->u.ship.bux[i] = -1; g->u.ship.buy[i] = -1; }
}
static void ship_key(mg_game_t *g, mg_key_t key) {
    if (key == MG_KEY_LEFT && g->u.ship.px > 0) g->u.ship.px = (int16_t)(g->u.ship.px - 12);
    else if (key == MG_KEY_RIGHT && g->u.ship.px < 240 - 24) g->u.ship.px = (int16_t)(g->u.ship.px + 12);
    else if (key == MG_KEY_OK)
        for (unsigned i = 0; i < 3; ++i)
            if (g->u.ship.buy[i] < 0) {
                g->u.ship.bux[i] = (int16_t)(g->u.ship.px + 8);
                g->u.ship.buy[i] = 210;
                break;
            }
}
static void ship_step(mg_game_t *g) {
    for (unsigned i = 0; i < 3; ++i)
        if (g->u.ship.buy[i] >= 0) {
            g->u.ship.buy[i] = (int16_t)(g->u.ship.buy[i] - 8);
            if (g->u.ship.buy[i] < 4) g->u.ship.buy[i] = -1;
        }
    for (unsigned e = 0; e < 5; ++e)
        if (g->u.ship.ey[e] >= 0) {
            g->u.ship.ey[e] = (int16_t)(g->u.ship.ey[e] + 1);
            if (g->u.ship.ey[e] > 220) { over(g); return; }
        }
    g->acc = (uint16_t)(g->acc + 20);
    if (g->acc >= 500) {
        g->acc = 0;
        for (unsigned e = 0; e < 5; ++e)
            if (g->u.ship.ey[e] < 0) {
                g->u.ship.ex[e] = (int16_t)(rnd(g) % 212);
                g->u.ship.ey[e] = 0;
                break;
            }
    }
    for (unsigned b = 0; b < 3; ++b) {
        if (g->u.ship.buy[b] < 0) continue;
        for (unsigned e = 0; e < 5; ++e) {
            if (g->u.ship.ey[e] < 0) continue;
            if (g->u.ship.bux[b] < g->u.ship.ex[e] || g->u.ship.bux[b] > g->u.ship.ex[e] + 24) continue;
            if (g->u.ship.buy[b] < g->u.ship.ey[e] || g->u.ship.buy[b] > g->u.ship.ey[e] + 16) continue;
            g->u.ship.buy[b] = -1;
            g->u.ship.ey[e] = -1;
            g->score = (uint16_t)(g->score + 10);
            break;
        }
    }
}

/* ---------------- 推箱子(5 关 7x7) ---------------- */
// b 位:1=墙,2=目标,4=箱子,8=玩家。
static const char *const SOKO[MG_SOKO_LEVELS] = {
    "#######"
    "#     #"
    "#  .  #"
    "#  $  #"
    "#  @  #"
    "#     #"
    "#######",
    "#######"
    "#     #"
    "# . . #"
    "# $ $ #"
    "#  @  #"
    "#     #"
    "#######",
    "#######"
    "# . . #"
    "# $ $ #"
    "#     #"
    "#     #"
    "#  @  #"
    "#######",
    "#######"
    "# . . #"
    "# $ $ #"
    "#  @  #"
    "#     #"
    "#     #"
    "#######",
    "#######"
    "# .   #"
    "#     #"
    "# $ #.#"
    "#  @$ #"
    "#     #"
    "#######",
};
static void soko_load(mg_game_t *g) {
    const char *src = SOKO[g->aux];
    for (unsigned i = 0; i < MG_SOKO_CELLS; ++i) {
        char c = src[i];
        g->u.soko.b[i] = c == '#' ? 1 : c == '.' ? 2 : c == '$' ? 4 :
                         c == '*' ? 6 : c == '@' ? 8 : c == '+' ? 10 : 0;
        if (c == '@' || c == '+') g->cursor = (uint8_t)i;
    }
}
static void soko_check(mg_game_t *g) {
    unsigned boxes = 0, on = 0;
    for (unsigned i = 0; i < MG_SOKO_CELLS; ++i)
        if (g->u.soko.b[i] & 4) { ++boxes; if (g->u.soko.b[i] & 2) ++on; }
    if (!boxes || boxes != on) return;
    if (g->aux + 1 >= MG_SOKO_LEVELS) { g->score = 100; over(g); return; }
    ++g->aux;
    g->score = (uint16_t)(g->aux * 20);
    soko_load(g);
}
static void sokoban_start(mg_game_t *g) {
    g->aux = 0;
    g->score = 0;
    soko_load(g);
}
static void sokoban_key(mg_game_t *g, mg_key_t key) {
    if (key == MG_KEY_OK) { soko_load(g); return; }  // 重来本关
    int step = key == MG_KEY_UP ? -7 : key == MG_KEY_DOWN ? 7 : key == MG_KEY_LEFT ? -1 : 1;
    if (key != MG_KEY_UP && key != MG_KEY_DOWN && key != MG_KEY_LEFT && key != MG_KEY_RIGHT) return;
    uint8_t *b = g->u.soko.b;
    int next = (int)g->cursor + step;
    if (next < 0 || next >= MG_SOKO_CELLS || (b[next] & 1)) return;
    if (b[next] & 4) {
        int push = next + step;
        if (push < 0 || push >= MG_SOKO_CELLS || (b[push] & 5)) return;
        b[push] |= 4;
        b[next] &= (uint8_t)~4;
    }
    b[g->cursor] &= (uint8_t)~8;
    g->cursor = (uint8_t)next;
    b[next] |= 8;
    soko_check(g);
}

/* ---------------- 滑块拼图 3x3 ---------------- */
static bool puz_solved(const mg_game_t *g) {
    for (unsigned i = 0; i < 8; ++i) if (g->u.puz.t[i] != i + 1) return false;
    return true;
}
static void puz_shuffle(mg_game_t *g) {
    for (unsigned k = 0; k < 200; ++k) {
        unsigned blank = 0;
        while (g->u.puz.t[blank]) ++blank;
        unsigned col = blank % 3, row = blank / 3;
        unsigned moves[4];
        unsigned n = 0;
        if (row) moves[n++] = blank - 3;
        if (row < 2) moves[n++] = blank + 3;
        if (col) moves[n++] = blank - 1;
        if (col < 2) moves[n++] = blank + 1;
        unsigned pick = moves[rnd(g) % n];
        g->u.puz.t[blank] = g->u.puz.t[pick];
        g->u.puz.t[pick] = 0;
    }
}
static void puzzle_start(mg_game_t *g) {
    for (unsigned i = 0; i < 9; ++i) g->u.puz.t[i] = (uint8_t)((i + 1) % 9);
    for (unsigned i = 0; i < 8 && puz_solved(g); ++i) puz_shuffle(g);
    g->u.puz.moves = 0;
    g->cursor = 0;
}
static void puzzle_key(mg_game_t *g, mg_key_t key) {
    unsigned col = g->cursor % 3, row = g->cursor / 3;
    switch (key) {
    case MG_KEY_UP: if (row) g->cursor = (uint8_t)(g->cursor - 3); break;
    case MG_KEY_DOWN: if (row < 2) g->cursor = (uint8_t)(g->cursor + 3); break;
    case MG_KEY_LEFT: if (col) --g->cursor; break;
    case MG_KEY_RIGHT: if (col < 2) ++g->cursor; break;
    case MG_KEY_OK: {
        unsigned cell = g->cursor;
        if (g->u.puz.t[cell]) {
            unsigned blank = 0;
            while (g->u.puz.t[blank]) ++blank;
            int dr = (int)(cell / 3) - (int)(blank / 3), dc = (int)(cell % 3) - (int)(blank % 3);
            if (dr * dr + dc * dc != 1) break;
            g->u.puz.t[blank] = g->u.puz.t[cell];
            g->u.puz.t[cell] = 0;
            ++g->u.puz.moves;
        }
        if (puz_solved(g)) {
            g->score = (uint16_t)(g->u.puz.moves < 70 ? 90 - g->u.puz.moves : 20);
            over(g);
        }
        break;
    }
    default: break;
    }
}

/* ---------------- 井字棋 3x3(人机) ---------------- */
static const uint8_t TTT_LINES[8][3] = {
    {0, 1, 2}, {3, 4, 5}, {6, 7, 8}, {0, 3, 6},
    {1, 4, 7}, {2, 5, 8}, {0, 4, 8}, {2, 4, 6},
};
static bool ttt_win(const uint8_t *b, uint8_t who) {
    for (unsigned i = 0; i < 8; ++i)
        if (b[TTT_LINES[i][0]] == who && b[TTT_LINES[i][1]] == who && b[TTT_LINES[i][2]] == who)
            return true;
    return false;
}
static void ttt_ai(mg_game_t *g) {
    uint8_t *b = g->u.ttt.b;
    for (unsigned i = 0; i < 9; ++i)
        if (!b[i]) {
            b[i] = 2;
            bool w = ttt_win(b, 2);
            b[i] = 0;
            if (w) { b[i] = 2; return; }
        }
    for (unsigned i = 0; i < 9; ++i)
        if (!b[i]) {
            b[i] = 1;
            bool w = ttt_win(b, 1);
            b[i] = 0;
            if (w) { b[i] = 2; return; }
        }
    static const uint8_t prefer[] = {4, 0, 2, 6, 8, 1, 3, 5, 7};
    for (unsigned k = 0; k < 9; ++k)
        if (!b[prefer[k]]) { b[prefer[k]] = 2; return; }
}
static void ttt_start(mg_game_t *g) {
    memset(g->u.ttt.b, 0, sizeof g->u.ttt.b);
    g->cursor = 4;
}
static void ttt_full_over(mg_game_t *g) {
    for (unsigned i = 0; i < 9; ++i) if (!g->u.ttt.b[i]) return;
    g->score = 50;
    over(g);
}
static void ttt_key(mg_game_t *g, mg_key_t key) {
    unsigned col = g->cursor % 3, row = g->cursor / 3;
    switch (key) {
    case MG_KEY_UP: if (row) g->cursor = (uint8_t)(g->cursor - 3); break;
    case MG_KEY_DOWN: if (row < 2) g->cursor = (uint8_t)(g->cursor + 3); break;
    case MG_KEY_LEFT: if (col) --g->cursor; break;
    case MG_KEY_RIGHT: if (col < 2) ++g->cursor; break;
    case MG_KEY_OK: {
        unsigned cell = g->cursor;
        if (g->u.ttt.b[cell]) break;
        g->u.ttt.b[cell] = 1;
        if (ttt_win(g->u.ttt.b, 1)) { g->score = 100; over(g); break; }
        ttt_full_over(g);
        if (g->mode == MG_OVER) break;
        ttt_ai(g);
        if (ttt_win(g->u.ttt.b, 2)) { g->score = 0; over(g); break; }
        ttt_full_over(g);
        break;
    }
    default: break;
    }
}

/* ---------------- 统一入口 ---------------- */
static void start(mg_game_t *g) {
    g->mode = MG_RUNNING;
    g->score = 0;
    g->ms = 0;
    g->acc = 0;
    g->aux = 0;
    g->aux2 = 0;
    g->cursor = 0;
    (void)rnd(g);  // 每局与上一局错开
    switch (g->id) {
    case MG_TETRIS: tetris_start(g); break;
    case MG_BREAKOUT: brk_start(g); break;
    case MG_MINES: mines_start(g); break;
    case MG_GOMOKU: gomoku_start(g); break;
    case MG_MEMORY: memory_start(g); break;
    case MG_WHACK: whack_start(g); break;
    case MG_SHOOTER: ship_start(g); break;
    case MG_SOKOBAN: sokoban_start(g); break;
    case MG_PUZZLE: puzzle_start(g); break;
    default: ttt_start(g); break;
    }
}
void mg_init(mg_game_t *g, mg_id_t id, uint16_t best, uint32_t seed) {
    memset(g, 0, sizeof(*g));
    g->id = (uint8_t)id;
    g->best = best;
    g->rng = seed ? seed : 0x9E3779B9u;
    start(g);
    g->mode = MG_READY;  // 首屏停在开始提示上
}
// 扫雷/五子棋/记忆/打地鼠/飞机/推箱子/拼图/井字棋用确定键做事,其余用于暂停。
static bool ok_is_action(mg_id_t id) {
    return id != MG_TETRIS && id != MG_BREAKOUT;
}
void mg_key(mg_game_t *g, mg_key_t key) {
    if (g->mode == MG_EXIT) return;
    if (key == MG_KEY_BACK) { g->mode = MG_EXIT; return; }
    if (g->mode == MG_READY || g->mode == MG_OVER) {
        if (key == MG_KEY_OK) start(g);
        return;
    }
    if (g->mode == MG_PAUSED) {
        if (key == MG_KEY_OK) g->mode = MG_RUNNING;
        return;
    }
    if (key == MG_KEY_OK && !ok_is_action((mg_id_t)g->id)) {
        g->mode = MG_PAUSED;
        return;
    }
    switch (g->id) {
    case MG_TETRIS: tetris_key(g, key); break;
    case MG_BREAKOUT: brk_key(g, key); break;
    case MG_MINES: mines_key(g, key); break;
    case MG_GOMOKU: gomoku_key(g, key); break;
    case MG_MEMORY: memory_key(g, key); break;
    case MG_WHACK: whack_key(g, key); break;
    case MG_SHOOTER: ship_key(g, key); break;
    case MG_SOKOBAN: sokoban_key(g, key); break;
    case MG_PUZZLE: puzzle_key(g, key); break;
    default: ttt_key(g, key); break;
    }
}
void mg_step(mg_game_t *g) {
    if (g->mode != MG_RUNNING) return;
    g->ms = (uint16_t)(g->ms + 20);
    switch (g->id) {
    case MG_TETRIS:
        g->acc = (uint16_t)(g->acc + 20);
        if (g->acc >= 500) { g->acc = 0; tet_drop(g); }
        break;
    case MG_BREAKOUT: brk_step(g); break;
    case MG_MEMORY: memory_step(g); break;
    case MG_WHACK: whack_step(g); break;
    case MG_SHOOTER: ship_step(g); break;
    default: break;
    }
}
void mg_tetris_cells(const mg_game_t *g, uint8_t out[4]) {
    const uint8_t *s = TET_S[g->u.tetris.piece][g->u.tetris.rot];
    for (unsigned i = 0; i < 4; ++i) out[i] = s[i];
}
unsigned mg_mines_near(const mg_game_t *g, unsigned cell) {
    return mine_around(g, (int)cell / 9, (int)cell % 9);
}
