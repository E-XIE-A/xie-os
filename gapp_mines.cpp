// XIE pixel Minesweeper (Beginner 9x9, 10 mines). Freestanding, integer math only.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"

extern volatile unsigned int ticks;

#define MN_W 9
#define MN_H 9
#define MN_N 81
#define MN_MINES 10
#define MN_CELL 18

// layout (client relative)
#define MN_PANEL_X 12
#define MN_PANEL_Y 12
#define MN_PANEL_W 166
#define MN_PANEL_H 37
#define MN_FIELD_X 12
#define MN_FIELD_Y 55
#define MN_FIELD_S 166
#define MN_CELLS_X 14
#define MN_CELLS_Y 57
#define MN_SMILE_X 84
#define MN_SMILE_Y 18
#define MN_SMILE_S 24
#define MN_FLAGB_X 61
#define MN_FLAGB_Y 20
#define MN_FLAGB_S 20
#define MN_CNT_X 16
#define MN_TIM_X 131
#define MN_LCD_Y 17

// game states
#define MS_READY 0
#define MS_PLAY 1
#define MS_LOST 2
#define MS_WON 3

static unsigned char mn_mine[MN_N];   // 1 = mine
static unsigned char mn_cnt[MN_N];    // neighbour mine counts
static unsigned char mn_st[MN_N];     // 0 covered, 1 revealed, 2 flagged
static int mn_state;
static int mn_revealed;
static int mn_flags;
static int mn_secs;
static int mn_hit;                    // index of the mine that killed us
static bool mn_flagmode;
static bool mn_press;                 // mouse button held on a cell
static unsigned int mn_rng;

static void mn_reset() {
    for (int i = 0; i < MN_N; i++) { mn_mine[i] = 0; mn_cnt[i] = 0; mn_st[i] = 0; }
    mn_state = MS_READY; mn_revealed = 0; mn_flags = 0; mn_secs = 0;
    mn_hit = -1; mn_press = false;
}

static unsigned int mn_rand() {
    unsigned int x = mn_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    mn_rng = x;
    return x;
}

static void mn_place(int safe) {
    mn_rng = (ticks * 2654435761u) ^ 0x9E3779B9u;
    if (mn_rng == 0) mn_rng = 1;
    int placed = 0;
    while (placed < MN_MINES) {
        int i = (int)(mn_rand() % MN_N);
        if (i == safe || mn_mine[i]) continue;
        mn_mine[i] = 1; placed++;
    }
    for (int i = 0; i < MN_N; i++) {
        int x = i % MN_W, y = i / MN_W, n = 0;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if ((dx || dy) && nx >= 0 && nx < MN_W && ny >= 0 && ny < MN_H && mn_mine[ny * MN_W + nx]) n++;
            }
        mn_cnt[i] = (unsigned char)n;
    }
}

// reveal cell i and flood-fill zero cells with an explicit stack
static void mn_reveal(int first) {
    int stk[MN_N];
    int sp = 0;
    if (mn_st[first] != 0) return;
    mn_st[first] = 1; mn_revealed++;
    if (mn_cnt[first] == 0) stk[sp++] = first;
    while (sp > 0) {
        int i = stk[--sp];
        int x = i % MN_W, y = i / MN_W;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if (nx < 0 || nx >= MN_W || ny < 0 || ny >= MN_H) continue;
                int j = ny * MN_W + nx;
                if (mn_st[j] != 0) continue;
                mn_st[j] = 1; mn_revealed++;
                if (mn_cnt[j] == 0) stk[sp++] = j;
            }
    }
}

static void mn_win() {
    mn_state = MS_WON;
    for (int i = 0; i < MN_N; i++) if (mn_mine[i]) mn_st[i] = 2;
    mn_flags = MN_MINES;
}

static void mn_cell_click(int i) {
    if (mn_state == MS_LOST || mn_state == MS_WON) return;
    if (mn_flagmode) {
        if (mn_st[i] == 0) { mn_st[i] = 2; mn_flags++; }
        else if (mn_st[i] == 2) { mn_st[i] = 0; mn_flags--; }
        return;
    }
    if (mn_st[i] != 0) return;
    if (mn_state == MS_READY) { mn_place(i); mn_state = MS_PLAY; mn_secs = 0; }
    if (mn_mine[i]) {
        mn_state = MS_LOST; mn_hit = i; mn_st[i] = 1;
        return;
    }
    mn_reveal(i);
    if (mn_revealed == MN_N - MN_MINES) mn_win();
}

// ---------------- drawing helpers ----------------
// 2px 3D edge inside a rect
static void mn_edge(int x, int y, int w, int h, unsigned int tl, unsigned int br) {
    gfx_fill(x, y, w - 1, 1, tl); gfx_fill(x, y, 1, h - 1, tl);
    gfx_fill(x + 1, y + 1, w - 3, 1, tl); gfx_fill(x + 1, y + 1, 1, h - 3, tl);
    gfx_fill(x + 1, y + h - 1, w - 1, 1, br); gfx_fill(x + w - 1, y + 1, 1, h - 1, br);
    gfx_fill(x + 2, y + h - 2, w - 3, 1, br); gfx_fill(x + w - 2, y + 2, 1, h - 3, br);
}
static void mn_raised(int x, int y, int w, int h) { mn_edge(x, y, w, h, C_HILITE, C_SHADOW); }
static void mn_sunken(int x, int y, int w, int h) { mn_edge(x, y, w, h, C_SHADOW, C_HILITE); }

static const unsigned char mn_seg[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };

// one 7-segment digit, 11x22. code 0..9, or 10 = minus sign
static void mn_digit(int x, int y, int code) {
    unsigned int on = 0xFF0000;
    int m = (code == 10) ? 64 : mn_seg[code];
    if (m & 1)  gfx_fill(x + 2, y, 7, 2, on);
    if (m & 2)  gfx_fill(x + 9, y + 2, 2, 8, on);
    if (m & 4)  gfx_fill(x + 9, y + 12, 2, 8, on);
    if (m & 8)  gfx_fill(x + 2, y + 20, 7, 2, on);
    if (m & 16) gfx_fill(x, y + 12, 2, 8, on);
    if (m & 32) gfx_fill(x, y + 2, 2, 8, on);
    if (m & 64) gfx_fill(x + 2, y + 10, 7, 2, on);
}

static void mn_lcd(int x, int y, int v) {
    gfx_fill(x, y, 43, 26, 0x000000);
    mn_sunken(x, y, 43, 26);
    int d0, d1, d2;
    if (v < 0) {
        if (v < -99) v = -99;
        v = -v; d0 = 10; d1 = v / 10; d2 = v % 10;
    } else {
        if (v > 999) v = 999;
        d0 = v / 100; d1 = (v / 10) % 10; d2 = v % 10;
    }
    mn_digit(x + 3, y + 2, d0);
    mn_digit(x + 16, y + 2, d1);
    mn_digit(x + 29, y + 2, d2);
}

static void mn_flag(int x, int y) {   // red flag glyph inside an 18x18 box at x,y
    for (int i = 0; i < 6; i++) {
        int d = 2 * i - 5; if (d < 0) d = -d;
        int w = 6 - d;
        gfx_fill(x + 9 - w, y + 3 + i, w, 1, 0xFF0000);
    }
    gfx_fill(x + 9, y + 3, 1, 9, 0x000000);
    gfx_fill(x + 7, y + 11, 5, 1, 0x000000);
    gfx_fill(x + 5, y + 12, 9, 2, 0x000000);
}

static void mn_mine_glyph(int x, int y) {
    for (int py = 0; py < 18; py++)
        for (int px = 0; px < 18; px++) {
            int dx = 2 * px - 17, dy = 2 * py - 17;
            if (dx * dx + dy * dy <= 81) gfx_pixel(x + px, y + py, 0x000000);
        }
    gfx_fill(x + 3, y + 8, 12, 2, 0x000000);
    gfx_fill(x + 8, y + 3, 2, 12, 0x000000);
    gfx_pixel(x + 4, y + 4, 0x000000); gfx_pixel(x + 13, y + 4, 0x000000);
    gfx_pixel(x + 4, y + 13, 0x000000); gfx_pixel(x + 13, y + 13, 0x000000);
    gfx_fill(x + 6, y + 6, 2, 2, 0xFFFFFF);
}

static const unsigned int mn_numcol[9] = { 0, 0x0000FF, 0x008000, 0xFF0000, 0x000080, 0x800000, 0x008080, 0x000000, 0x808080 };

static void mn_draw_cell(int cx, int cy, int i) {
    int x = cx + MN_CELLS_X + (i % MN_W) * MN_CELL;
    int y = cy + MN_CELLS_Y + (i / MN_W) * MN_CELL;
    int st = mn_st[i];
    bool over = (mn_state == MS_LOST);
    if (over && mn_mine[i] && st != 2) st = 1;          // show mines on loss
    if (st == 0 || (st == 2 && !(over && !mn_mine[i]))) {
        gfx_fill(x, y, MN_CELL, MN_CELL, C_FACE);
        mn_raised(x, y, MN_CELL, MN_CELL);
        if (st == 2) mn_flag(x, y);
        return;
    }
    // revealed look
    gfx_fill(x, y, MN_CELL, MN_CELL, C_FACE);
    gfx_fill(x, y, MN_CELL, 1, C_SHADOW);
    gfx_fill(x, y, 1, MN_CELL, C_SHADOW);
    if (st == 2) {                                       // wrongly flagged on loss
        mn_mine_glyph(x, y);
        for (int k = 3; k < 15; k++) { gfx_pixel(x + k, y + k, 0xFF0000); gfx_pixel(x + 17 - k, y + k, 0xFF0000); }
        return;
    }
    if (mn_mine[i]) {
        if (i == mn_hit) gfx_fill(x + 1, y + 1, MN_CELL - 1, MN_CELL - 1, 0xFF0000);
        mn_mine_glyph(x, y);
        return;
    }
    int n = mn_cnt[i];
    if (n > 0) {
        gfx_char(x + 5, y + 1, (unsigned char)('0' + n), mn_numcol[n], -1);
        gfx_char(x + 6, y + 1, (unsigned char)('0' + n), mn_numcol[n], -1);
    }
}

static void mn_face(int x, int y) {
    gfx_fill(x, y, MN_SMILE_S, MN_SMILE_S, C_FACE);
    mn_raised(x, y, MN_SMILE_S, MN_SMILE_S);
    int cx = x + 12, cy = y + 12;           // face centre (pixel grid 0.5 offset ignored)
    for (int py = -10; py <= 10; py++)
        for (int px = -10; px <= 10; px++) {
            int d = px * px + py * py;
            if (d <= 72) gfx_pixel(cx + px, cy + py, 0xFFFF00);
            else if (d <= 90) gfx_pixel(cx + px, cy + py, 0x000000);
        }
    unsigned int k = 0x000000;
    if (mn_state == MS_LOST) {
        for (int t = 0; t < 5; t++) {
            gfx_pixel(cx - 5 + t, cy - 4 + t, k); gfx_pixel(cx - 1 - t, cy - 4 + t, k);
            gfx_pixel(cx + 1 + t, cy - 4 + t, k); gfx_pixel(cx + 5 - t, cy - 4 + t, k);
        }
        gfx_fill(cx - 3, cy + 4, 6, 1, k);
        gfx_pixel(cx - 4, cy + 5, k); gfx_pixel(cx + 3, cy + 5, k);
        return;
    }
    if (mn_state == MS_WON) {
        gfx_fill(cx - 6, cy - 4, 13, 2, k);
        gfx_fill(cx - 5, cy - 4, 4, 4, k);
        gfx_fill(cx + 2, cy - 4, 4, 4, k);
    } else {
        gfx_fill(cx - 4, cy - 4, 2, 3, k);
        gfx_fill(cx + 2, cy - 4, 2, 3, k);
    }
    if (mn_press && mn_state != MS_WON) {
        gfx_fill(cx - 1, cy + 2, 3, 3, k);       // "ooh"
    } else {
        gfx_pixel(cx - 4, cy + 2, k); gfx_pixel(cx - 3, cy + 3, k);
        gfx_fill(cx - 2, cy + 4, 4, 1, k);
        gfx_pixel(cx + 2, cy + 3, k); gfx_pixel(cx + 3, cy + 2, k);
    }
}

static void mn_flagbtn(int x, int y) {
    gfx_fill(x, y, MN_FLAGB_S, MN_FLAGB_S, C_FACE);
    if (mn_flagmode) {
        mn_sunken(x, y, MN_FLAGB_S, MN_FLAGB_S);
        mn_flag(x + 2, y + 2);
    } else {
        mn_raised(x, y, MN_FLAGB_S, MN_FLAGB_S);
        mn_flag(x + 1, y + 1);
    }
}

static void mn_init(GWin* w) { (void)w; mn_flagmode = false; mn_reset(); }

static void mn_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, 190, 255, C_FACE);
    gfx_fill(cx + MN_PANEL_X, cy + MN_PANEL_Y, MN_PANEL_W, MN_PANEL_H, C_FACE);
    mn_sunken(cx + MN_PANEL_X, cy + MN_PANEL_Y, MN_PANEL_W, MN_PANEL_H);
    mn_lcd(cx + MN_CNT_X, cy + MN_LCD_Y, MN_MINES - mn_flags);
    mn_lcd(cx + MN_TIM_X, cy + MN_LCD_Y, mn_secs);
    mn_flagbtn(cx + MN_FLAGB_X, cy + MN_FLAGB_Y);
    mn_face(cx + MN_SMILE_X, cy + MN_SMILE_Y);
    gfx_fill(cx + MN_FIELD_X, cy + MN_FIELD_Y, MN_FIELD_S, MN_FIELD_S, C_FACE);
    mn_sunken(cx + MN_FIELD_X, cy + MN_FIELD_Y, MN_FIELD_S, MN_FIELD_S);
    for (int i = 0; i < MN_N; i++) mn_draw_cell(cx, cy, i);
}

static bool mn_click(GWin* w, int x, int y) {
    (void)w;
    if (x >= MN_SMILE_X && x < MN_SMILE_X + MN_SMILE_S && y >= MN_SMILE_Y && y < MN_SMILE_Y + MN_SMILE_S) {
        mn_reset(); return true;
    }
    if (x >= MN_FLAGB_X && x < MN_FLAGB_X + MN_FLAGB_S && y >= MN_FLAGB_Y && y < MN_FLAGB_Y + MN_FLAGB_S) {
        mn_flagmode = !mn_flagmode; return true;
    }
    int fx = x - MN_CELLS_X, fy = y - MN_CELLS_Y;
    if (fx < 0 || fy < 0 || fx >= MN_W * MN_CELL || fy >= MN_H * MN_CELL) return false;
    int i = (fy / MN_CELL) * MN_W + fx / MN_CELL;
    mn_press = (mn_state == MS_READY || mn_state == MS_PLAY) && !mn_flagmode;
    mn_cell_click(i);
    if (mn_state != MS_PLAY && mn_state != MS_READY) mn_press = false;
    return true;
}

static bool mn_move(GWin* w, int x, int y, bool left_down) { (void)w; (void)x; (void)y; (void)left_down; return false; }

static bool mn_release(GWin* w, int x, int y) {
    (void)w; (void)x; (void)y;
    if (mn_press) { mn_press = false; return true; }
    return false;
}

static bool mn_key(GWin* w, int key) {
    (void)w;
    if (key == 'f' || key == 'F') { mn_flagmode = !mn_flagmode; return true; }
    if (key == 'r' || key == 'R' || key == 'n' || key == 'N') { mn_reset(); return true; }
    return false;
}

static bool mn_tick(GWin* w) {
    (void)w;
    if (mn_state == MS_PLAY && mn_secs < 999) { mn_secs++; return true; }
    return false;
}

const GApp gapp_mines = {
    "Minesweeper", icon16_mines, 190, 255,
    mn_init, mn_draw, mn_click, mn_move, mn_release, mn_key, mn_tick, 0
};
