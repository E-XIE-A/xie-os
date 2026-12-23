// XIE To-Do: a list of things to do, kept in /Documents/todo.txt on the data drive (one line per item: "1 " done or "0 " not done).
// Type and press Enter to add. Click the box (or press Tab) to tick the chosen item. Up/Down choose, Delete removes.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_fat.h"

#define TW 460
#define TH 400
#define MAXI 40                                     // items
#define MAXT 52                                     // letters per item
#define ROW_Y 60
#define ROW_H 26
#define ROWS 12                                     // rows that fit in the window
#define COL_TEXT 0x14202E
#define COL_DIM  0x8090A0

static char g_item[MAXI][MAXT + 1];
static bool g_done[MAXI];
static int g_n = 0, g_sel = -1, g_top = 0;          // count, chosen item, first row shown
static char g_in[MAXT + 1]; static int g_inn = 0;   // what is being typed
static char g_msg[48];

static void set_msg(const char* s) { int i = 0; for (; s[i] && i < 47; i++) g_msg[i] = s[i]; g_msg[i] = 0; }

static void save() {
    static char buf[MAXI * (MAXT + 3)];
    unsigned int n = 0;
    for (int i = 0; i < g_n; i++) {
        buf[n++] = g_done[i] ? '1' : '0'; buf[n++] = ' ';
        for (int k = 0; g_item[i][k]; k++) buf[n++] = g_item[i][k];
        buf[n++] = '\n';
    }
    FatEntry e;
    if (!fat_ok()) { set_msg("No data drive: the list is not saved."); return; }
    if (!fat_resolve("/Documents", &e)) { unsigned int c; fat_mkdir(fat_root(), "Documents", &c); }
    set_msg(fat_write_file("/Documents/todo.txt", buf, n) ? "" : "Could not save the list.");
}
static void load() {
    static char buf[MAXI * (MAXT + 3) + 1];
    unsigned int got = 0;
    g_n = 0;
    if (!fat_ok() || !fat_read_file("/Documents/todo.txt", buf, sizeof(buf) - 1, &got)) return;
    unsigned int i = 0;
    while (i < got && g_n < MAXI) {
        unsigned int e = i; while (e < got && buf[e] != '\n') e++;
        if (e - i >= 2) {
            g_done[g_n] = buf[i] == '1';
            int k = 0; for (unsigned int j = i + 2; j < e && k < MAXT; j++) if (buf[j] >= 32 && buf[j] < 127) g_item[g_n][k++] = buf[j];
            g_item[g_n][k] = 0;
            if (k) g_n++;
        }
        i = e + 1;
    }
}
static void keep_visible() { if (g_sel < g_top) g_top = g_sel; if (g_sel >= g_top + ROWS) g_top = g_sel - ROWS + 1; if (g_top < 0) g_top = 0; }
static void add() {
    if (!g_inn) return;
    if (g_n == MAXI) { set_msg("The list is full (40 items)."); return; }
    for (int k = 0; k <= g_inn; k++) g_item[g_n][k] = g_in[k];
    g_done[g_n] = false; g_sel = g_n; g_n++; g_inn = 0; g_in[0] = 0;
    keep_visible(); save();
}
static void remove_sel() {
    if (g_sel < 0 || g_sel >= g_n) return;
    for (int i = g_sel; i < g_n - 1; i++) { for (int k = 0; k <= MAXT; k++) g_item[i][k] = g_item[i + 1][k]; g_done[i] = g_done[i + 1]; }
    g_n--; if (g_sel >= g_n) g_sel = g_n - 1;
    keep_visible(); save();
}
static void toggle(int i) { if (i >= 0 && i < g_n) { g_done[i] = !g_done[i]; save(); } }

static void td_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, TW, TH, 0xF6F9FD);
    gfx_text(cx + 12, cy + 8, "New item (Enter adds it):", COL_DIM, -1);
    gfx_fill(cx + 12, cy + 26, TW - 24, 26, 0xFFFFFF); gfx_rect(cx + 12, cy + 26, TW - 24, 26, 0x8CA2BD);
    gfx_text(cx + 18, cy + 31, g_in, COL_TEXT, -1);
    gfx_fill(cx + 18 + g_inn * 8, cy + 31, 2, 16, COL_TEXT);
    for (int r = 0; r < ROWS && g_top + r < g_n; r++) {
        int i = g_top + r, y = cy + ROW_Y + r * ROW_H;
        if (i == g_sel) gfx_fill(cx + 10, y, TW - 20, ROW_H - 2, 0xDCE6F2);
        gfx_rect(cx + 16, y + 5, 14, 14, 0x60708A);
        if (g_done[i]) { gfx_fill(cx + 19, y + 8, 8, 8, 0x2E8B57); }
        gfx_text(cx + 40, y + 4, g_item[i], g_done[i] ? COL_DIM : COL_TEXT, -1);
        if (g_done[i]) gfx_fill(cx + 40, y + 12, gfx_text_width(g_item[i]), 1, COL_DIM);    // crossed out
    }
    if (!g_n) gfx_text(cx + 16, cy + ROW_Y + 6, "Nothing to do yet.", COL_DIM, -1);
    int left = 0; for (int i = 0; i < g_n; i++) if (!g_done[i]) left++;
    char s[64]; int n = 0; int v = left; char t[4]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) s[n++] = t[--k];
    const char* tail = " left.  Up/Down choose, Tab ticks, Delete removes."; while (*tail) s[n++] = *tail++; s[n] = 0;
    gfx_text(cx + 12, cy + TH - 40, s, COL_DIM, -1);
    if (g_msg[0]) gfx_text(cx + 12, cy + TH - 20, g_msg, 0xB04030, -1);
}
static bool td_click(GWin* w, int x, int y) {
    (void)w;
    if (y < ROW_Y) return false;
    int i = g_top + (y - ROW_Y) / ROW_H;
    if (i >= g_n || (y - ROW_Y) / ROW_H >= ROWS) return false;
    g_sel = i;
    if (x >= 12 && x < 36) toggle(i);
    return true;
}
static bool td_key(GWin* w, int key) {
    (void)w;
    if (key == '\n') { add(); return true; }
    if (key == '\b') { if (g_inn) g_in[--g_inn] = 0; return true; }
    if (key == '\t') { toggle(g_sel); return true; }
    if (key == 16) { remove_sel(); return true; }                         // Delete
    if (key == 1) { if (g_sel > 0) g_sel--; else if (g_n) g_sel = 0; keep_visible(); return true; }
    if (key == 2) { if (g_sel < g_n - 1) g_sel++; keep_visible(); return true; }
    if (key >= 32 && key < 127 && g_inn < MAXT) { g_in[g_inn++] = (char)key; g_in[g_inn] = 0; return true; }
    return false;
}
static void td_init(GWin* w) { (void)w; g_inn = 0; g_in[0] = 0; g_msg[0] = 0; g_top = 0; load(); g_sel = g_n ? 0 : -1; }

const GApp gapp_todo = { "To-Do", icon16_calc, TW, TH, td_init, td_draw, td_click, 0, 0, td_key, 0, 0, 0 };
