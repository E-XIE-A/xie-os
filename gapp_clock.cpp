// XIE Clock and Calendar: an analog clock, the digital time, and a month calendar (arrows change the month).
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"

void shell_datetime(int* y, int* mo, int* d, int* h24, int* mi, int* s);   // gfx_shell.cpp (reads the CMOS clock)

#define CW 560
#define CH 340
static int view_y = 0, view_m = 0;             // month shown in the calendar (0 = follow today)
static int ty, tm, td, th, tmi, ts;            // today / now

// sin(i * 6 degrees) * 1000 for i = 0..15 (a quarter turn); the other quarters come from symmetry
static const int sin_q[16] = { 0, 105, 208, 309, 407, 500, 588, 669, 743, 809, 866, 914, 951, 978, 995, 1000 };
static int sin60(int i) {                      // i in 0..59 (one minute mark = 6 degrees)
    i = ((i % 60) + 60) % 60;
    if (i <= 15) return sin_q[i];
    if (i <= 30) return sin_q[30 - i];
    if (i <= 45) return -sin_q[i - 30];
    return -sin_q[60 - i];
}
static int cos60(int i) { return sin60(i + 15); }

static void disc(int cx, int cy, int r, unsigned c) {
    for (int dy = -r; dy <= r; dy++) {
        int dx = 0; while ((dx + 1) * (dx + 1) + dy * dy <= r * r) dx++;
        gfx_fill(cx - dx, cy + dy, 2 * dx + 1, 1, c);
    }
}
static void line(int x0, int y0, int x1, int y1, unsigned c, int t) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    while (true) {
        gfx_fill(x0 - t / 2, y0 - t / 2, t, t, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
static void hand(int cx, int cy, int mark60, int length, int thick, unsigned c) {
    line(cx, cy, cx + sin60(mark60) * length / 1000, cy - cos60(mark60) * length / 1000, c, thick);
}
static int days_in(int y, int m) {
    static const int d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m - 1];
}
static int weekday(int y, int m, int d) {      // 0 = Sunday (Sakamoto's method)
    static const int t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}
static int num(char* o, int v) { char t[12]; int n = 0, l = 0; if (v == 0) t[n++] = '0'; while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) o[l++] = t[--n]; o[l] = 0; return l; }
static void two(char* o, int v) { o[0] = (char)('0' + v / 10); o[1] = (char)('0' + v % 10); }

static const char* const month_name[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static const char* const day_name[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };

static void cl_draw(GWin* w, int cx, int cy) {
    (void)w;
    shell_datetime(&ty, &tm, &td, &th, &tmi, &ts);
    gfx_gradient_v(cx, cy, CW, CH, 0xF6F9FD, 0xDDE7F3);
    // analog clock
    int fx = cx + 130, fy = cy + 130;
    disc(fx, fy + 4, 112, 0xB8C4D4);
    disc(fx, fy, 112, 0x46587A);
    disc(fx, fy, 106, 0xF6F9FF);
    disc(fx, fy, 100, 0xFFFFFF);
    for (int i = 0; i < 60; i++) {
        int big = (i % 5 == 0);
        int r0 = big ? 82 : 92, r1 = 96;
        line(fx + sin60(i) * r0 / 1000, fy - cos60(i) * r0 / 1000, fx + sin60(i) * r1 / 1000, fy - cos60(i) * r1 / 1000, big ? 0x2A3A52 : 0x8A98AE, big ? 3 : 1);
    }
    int hm = (th % 12) * 5 + tmi / 12;
    hand(fx, fy, hm, 52, 6, 0x22324A);
    hand(fx, fy, tmi, 78, 4, 0x22324A);
    hand(fx, fy, ts, 88, 2, 0xD03A2E);
    disc(fx, fy, 6, 0xD03A2E);
    // digital time and date
    int h12 = th % 12; if (h12 == 0) h12 = 12;
    char t[24]; int n = num(t, h12); t[n++] = ':'; two(t + n, tmi); n += 2; t[n++] = ':'; two(t + n, ts); n += 2; t[n++] = ' '; t[n++] = th >= 12 ? 'P' : 'A'; t[n++] = 'M'; t[n] = 0;
    gfx_text_bold(fx - n * 4, cy + 262, t, 0x14202E, -1);
    char dt[40]; n = 0;
    static const char* const wd[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    const char* s = wd[weekday(ty, tm, td)]; while (*s) dt[n++] = *s++;
    dt[n++] = ','; dt[n++] = ' '; s = month_name[tm - 1]; while (*s) dt[n++] = *s++;
    dt[n++] = ' '; n += num(dt + n, td); dt[n++] = ','; dt[n++] = ' '; n += num(dt + n, ty); dt[n] = 0;
    gfx_text(fx - n * 4, cy + 288, dt, 0x405060, -1);
    // calendar
    int vy = view_y ? view_y : ty, vm = view_y ? view_m : tm;
    int gx = cx + 290, gy = cy + 20;
    gfx_text_bold(gx + 90 - 4 * 0, gy, month_name[vm - 1], 0x14202E, -1);
    { char yy[8]; num(yy, vy); gfx_text_bold(gx + 90 + 8 * 10, gy, yy, 0x14202E, -1); }
    gfx_gradient_v(gx, gy - 4, 28, 24, 0xFDFEFF, 0xDCE6F2); gfx_rect(gx, gy - 4, 28, 24, 0x8CA2BD); gfx_text(gx + 10, gy, "<", 0x14202E, -1);
    gfx_gradient_v(gx + 242, gy - 4, 28, 24, 0xFDFEFF, 0xDCE6F2); gfx_rect(gx + 242, gy - 4, 28, 24, 0x8CA2BD); gfx_text(gx + 252, gy, ">", 0x14202E, -1);
    for (int i = 0; i < 7; i++) gfx_text(gx + i * 38 + 10, gy + 36, day_name[i], i == 0 || i == 6 ? 0xB04030 : 0x405060, -1);
    gfx_hline(gx, gy + 56, 266, 0xA9BBD2);
    int first = weekday(vy, vm, 1), dn = days_in(vy, vm);
    for (int d = 1; d <= dn; d++) {
        int pos = first + d - 1, col = pos % 7, row = pos / 7;
        int x = gx + col * 38, y = gy + 62 + row * 30;
        bool today = (vy == ty && vm == tm && d == td);
        if (today) { gfx_fill(x, y, 36, 26, 0x3D82D0); gfx_rect(x, y, 36, 26, 0x1F5FA8); }
        char b[4]; int l = num(b, d);
        gfx_text(x + 18 - l * 4, y + 5, b, today ? 0xFFFFFF : (col == 0 || col == 6 ? 0xB04030 : 0x14202E), -1);
    }
}
static bool cl_click(GWin* w, int x, int y) {
    (void)w;
    int gx = 290, gy = 20;
    int dir = 0;
    if (y >= gy - 4 && y < gy + 20) { if (x >= gx && x < gx + 28) dir = -1; else if (x >= gx + 242 && x < gx + 270) dir = 1; }
    if (x >= 0 && dir == 0 && y >= CH - 40 && x >= gx) { view_y = 0; return true; }       // click below the calendar: back to today
    if (!dir) return false;
    int vy = view_y ? view_y : ty, vm = view_y ? view_m : tm;
    vm += dir; if (vm < 1) { vm = 12; vy--; } if (vm > 12) { vm = 1; vy++; }
    view_y = vy; view_m = vm;
    return true;
}
static bool cl_key(GWin* w, int key) {
    if (key == 3) return cl_click(w, 296, 24);
    if (key == 4) return cl_click(w, 296 + 244, 24);
    if (key == 'T' || key == 't') { view_y = 0; return true; }
    return false;
}
static bool cl_tick(GWin* w) { (void)w; return true; }
static void cl_init(GWin* w) { (void)w; view_y = 0; shell_datetime(&ty, &tm, &td, &th, &tmi, &ts); }

const GApp gapp_clock = { "Clock and Calendar", icon16_clock, CW, CH, cl_init, cl_draw, cl_click, 0, 0, cl_key, cl_tick, 0 };
