// XIE Calendar: one month at a time, today marked. Left/right arrows (or the < > buttons) change the month.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"

void shell_datetime(int* y, int* mo, int* d, int* h24, int* mi, int* s);   // today's date from the PC clock (works in the kernel and in the app box)
static void shell_today(int* y, int* m, int* d) { int h, mi, se; shell_datetime(y, m, d, &h, &mi, &se); }

#define CW 420
#define CH 330
#define S_YEAR 0                                    // GWin::s[0] = the year shown
#define S_MON  1                                    // GWin::s[1] = the month shown (1..12)
#define CELL_W 56
#define CELL_H 36
#define GRID_X 14
#define GRID_Y 82
#define COL_TEXT 0x14202E
#define COL_DIM  0x8090A0
#define COL_EDGE 0xC8D2DE
#define COL_TODAY 0x3D7FD0

static const char* const month_name[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static const char* const day_name[7] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };

static bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int days_in(int y, int m) { static const int d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 }; return (m == 2 && leap(y)) ? 29 : d[m - 1]; }
// Day of the week, 0 = Monday ... 6 = Sunday (a known formula: count days with a small table per month, years shifted for Jan/Feb).
static int weekday(int y, int m, int d) {
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y -= 1;
    int sun0 = (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;   // 0 = Sunday
    return (sun0 + 6) % 7;
}
static void put_num(char* o, int v) { char t[8]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); int n = 0; while (k) o[n++] = t[--k]; o[n] = 0; }

static void move(GWin* w, int by) {                 // by = -1 back, +1 forward
    int m = w->s[S_MON] + by, y = w->s[S_YEAR];
    if (m < 1) { m = 12; y--; }
    if (m > 12) { m = 1; y++; }
    w->s[S_MON] = m; w->s[S_YEAR] = y;
}
static void go_today(GWin* w) { int y, m, d; shell_today(&y, &m, &d); w->s[S_YEAR] = y; w->s[S_MON] = m; }

static void button(int x, int y, int bw, const char* t) {
    gfx_fill(x, y, bw, 26, 0xDCE6F2); gfx_rect(x, y, bw, 26, 0x8CA2BD);
    gfx_text(x + (bw - gfx_text_width(t)) / 2, y + 5, t, COL_TEXT, -1);
}
static void cal_draw(GWin* w, int cx, int cy) {
    int y = w->s[S_YEAR], m = w->s[S_MON], ty, tm, td;
    shell_today(&ty, &tm, &td);
    gfx_fill(cx, cy, CW, CH, 0xF6F9FD);
    char title[32]; int n = 0; for (const char* p = month_name[m - 1]; *p; p++) title[n++] = *p; title[n++] = ' '; put_num(title + n, y);
    gfx_text_bold(cx + GRID_X, cy + 18, title, COL_TEXT, -1);
    button(cx + 238, cy + 12, 32, "<"); button(cx + 274, cy + 12, 32, ">"); button(cx + 314, cy + 12, 86, "Today");
    for (int i = 0; i < 7; i++) gfx_text(cx + GRID_X + i * CELL_W + 16, cy + GRID_Y - 22, day_name[i], i >= 5 ? 0xB05040 : COL_DIM, -1);
    int first = weekday(y, m, 1), days = days_in(y, m);
    for (int d = 1; d <= days; d++) {
        int slot = first + d - 1, gx = cx + GRID_X + (slot % 7) * CELL_W, gy = cy + GRID_Y + (slot / 7) * CELL_H;
        bool today = (y == ty && m == tm && d == td);
        gfx_fill(gx + 1, gy + 1, CELL_W - 2, CELL_H - 2, today ? COL_TODAY : 0xFFFFFF);
        gfx_rect(gx, gy, CELL_W, CELL_H, COL_EDGE);
        char num[4]; put_num(num, d);
        gfx_text(gx + 8, gy + 4, num, today ? 0xFFFFFF : ((slot % 7) >= 5 ? 0xB05040 : COL_TEXT), -1);
    }
}
static bool cal_click(GWin* w, int x, int y) {
    if (y < 12 || y >= 38) return false;
    if (x >= 238 && x < 270) { move(w, -1); return true; }
    if (x >= 274 && x < 306) { move(w, 1); return true; }
    if (x >= 314 && x < 400) { go_today(w); return true; }
    return false;
}
static bool cal_key(GWin* w, int key) {
    if (key == 3 || key == 17) { move(w, -1); return true; }      // left arrow, Page Up
    if (key == 4 || key == 18) { move(w, 1); return true; }       // right arrow, Page Down
    if (key == 't' || key == 'T' || key == 14) { go_today(w); return true; }   // T or Home
    return false;
}
static void cal_init(GWin* w) { go_today(w); }

const GApp gapp_cal = { "Calendar", icon16_calc, CW, CH, cal_init, cal_draw, cal_click, 0, 0, cal_key, 0, 0, 0 };
