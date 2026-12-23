// gfx_shell.cpp : the pixel desktop: wallpaper, icons, taskbar, Start menu and the main event loop.
#include "gfx.h"
#include "gfx_task.h"
#include "gfx_win.h"
#include "gfx_audio.h"
#include "gfx_fat.h"
#include "gfx_assets.h"
#include "gfx_shell.h"
#include "gfx_assist.h"
void r3_assist_bg();                                     // gapp_r3_apps.cpp: once a second, keeps the Assistant's reminders running
#include "gfx_net.h"
#include "gfx_vista.h"
#include "gfx_cfg.h"
#include "gfx_dlg.h"

// ---- things that live in kernel.cpp / gfx_dlg.cpp ----
extern volatile unsigned int ticks;
extern volatile int mouse_x, mouse_y;
extern volatile bool mouse_prev_left;
extern volatile bool mouse_listening;
extern volatile bool wake_on_second;
extern bool mouse_present;
extern char os_name[16];
char read_key();
void open_app(Terminal& term, int app);
void reboot_now();
void power_off();
int  gdlg_shutdown(int initial);
void gdlg_restart_screen();
void gdlg_shutdown_screen();

// ---- port I/O ----
static inline unsigned char sh_inb(unsigned short port) {
    unsigned char v;
    asm volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void sh_outb(unsigned short port, unsigned char v) {
    asm volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}

// ---- layout constants ----
#define TB_Y      (GFX_HT - 40)
#define TB_H      40
#define ORB_UP    16            // the Start orb sticks out above the taskbar
#define ICON_COUNT 19
#define CELL_W    96
#define CELL_H    92
#define CELL_HIT  78

// Action codes: 0..5 = text app number, 100+GA_* = pixel window, 200 restart, 201 shut down
#define ACT_RESTART  200
#define ACT_SHUTDOWN 201
static int g_net_x = 0, g_net_w = 0;                   // where the network address in the top bar is (click it: Network window)

static const char* const icon_label[ICON_COUNT] = {
    "Computer", "Notepad", "Files", "Calculator", "Terminal", "Snake", "Settings", "Paint", "Minesweeper", "Media Player",
    "Pictures", "Clock", "Task Manager", "Code", "Photo Lab", "Video Editor", "Web", "Assistant", "Beats"
};
static const int icon_action[ICON_COUNT] = {
    100 + GA_SYSINFO, 100 + GA_NOTEPAD, 100 + GA_EXPLORER, 100 + GA_CALC, 100 + GA_TERMINAL, 100 + GA_SNAKE, 100 + GA_CONTROL, 100 + GA_PAINT, 100 + GA_MINES, 100 + GA_MEDIA,
    100 + GA_PICTURES, 100 + GA_CLOCK, 100 + GA_TASKMGR, 100 + GA_CODE, 100 + GA_IMAGE, 100 + GA_VIDEO, 100 + GA_BROWSER, 100 + GA_ASSIST, 100 + GA_BEATS
};
static const VIcon* icon_vicon(int i) {
    switch (i) {
    case 0: return &vicon_computer;
    case 1: return &vicon_notes;
    case 2: return &vicon_files;
    case 3: return &vicon_calc;
    case 4: return &vicon_terminal;
    case 5: return &vicon_snake;
    case 6: return &vicon_settings;
    case 7: return &vicon_paint;
    case 9: return &vicon_media;
    case 10: return &vicon_pictures;
    case 11: return &vicon_clock;
    case 12: return &vicon_taskmgr;
    case 13: return &vicon_notes;
    case 14: return &vicon_paint;
    case 15: return &vicon_media;
    case 16: return &vicon_computer;
    case 17: return &vicon_help;
    case 18: return &vicon_media;
    default: return &vicon_mines;
    }
}
static int icon_x(int i) { return 6 + (i / 5) * CELL_W; }
static int icon_y(int i) { return 8 + (i % 5) * CELL_H; }

// ---- start menu table ----
#define MENU_N 29
static const char* const menu_label[MENU_N] = {
    "Notepad", "Files", "Pictures", "Media Player", "Calculator", "Clock", "Terminal", "Paint", "Snake", "Minesweeper", 0,
    "Code", "Photo Lab", "Video Editor", "Web Browser", "Assistant", "Beats", "Unit Converter", "Calendar", "To-Do", "PDF Reader", 0,
    "Settings", "Task Manager", "Help", 0, "System Info", "Restart...", "Shut Down..."
};
static const int menu_action[MENU_N] = {
    100 + GA_NOTEPAD, 100 + GA_EXPLORER, 100 + GA_PICTURES, 100 + GA_MEDIA, 100 + GA_CALC, 100 + GA_CLOCK, 100 + GA_TERMINAL, 100 + GA_PAINT, 100 + GA_SNAKE, 100 + GA_MINES, -1,
    100 + GA_CODE, 100 + GA_IMAGE, 100 + GA_VIDEO, 100 + GA_BROWSER, 100 + GA_ASSIST, 100 + GA_BEATS, 100 + GA_UNITS, 100 + GA_CAL, 100 + GA_TODO, 100 + GA_PDF, -1,
    100 + GA_CONTROL, 100 + GA_TASKMGR, 100 + GA_HELP, -1, 100 + GA_SYSINFO, ACT_RESTART, ACT_SHUTDOWN
};
static const VIcon* menu_vicon(int i) {       // 0 = no picture (Restart / Shut Down draw their own glyph)
    switch (i) {
    case 0: return &vicon_notes;
    case 1: return &vicon_files;
    case 2: return &vicon_pictures;
    case 3: return &vicon_media;
    case 4: return &vicon_calc;
    case 5: return &vicon_clock;
    case 6: return &vicon_terminal;
    case 7: return &vicon_paint;
    case 8: return &vicon_snake;
    case 9: return &vicon_mines;
    case 11: return &vicon_notes;
    case 12: return &vicon_paint;
    case 13: return &vicon_media;
    case 14: return &vicon_computer;
    case 15: return &vicon_help;
    case 16: return &vicon_media;
    case 17: return &vicon_calc;
    case 18: return &vicon_clock;
    case 19: return &vicon_notes;
    case 20: return &vicon_files;
    case 22: return &vicon_settings;
    case 23: return &vicon_taskmgr;
    case 24: return &vicon_help;
    case 26: return &vicon_computer;
    default: return 0;
    }
}
#define MX 6
#define MW 250
#define MENU_ITEM_H 30
#define MENU_SEP_H  10
#define BANNER_W 0

static int menu_height() {
    int h = 14 + 44;       // 14 px padding + 44 px header strip ("XIE" and the dino)
    for (int i = 0; i < MENU_N; i++) h += menu_label[i] ? MENU_ITEM_H : MENU_SEP_H;
    return h;
}
static int menu_top() { return gfx_dark ? 44 : TB_Y - 6 - menu_height(); }
// y of entry i
static int menu_entry_y(int i) {
    int y = menu_top() + 7 + 44;
    for (int k = 0; k < i; k++) y += menu_label[k] ? MENU_ITEM_H : MENU_SEP_H;
    return y;
}
// entry under point, or -1 (separators and outside give -1)
static int menu_hit(int x, int y) {
    if (x < MX + 6 || x >= MX + MW - 6) return -1;
    for (int i = 0; i < MENU_N; i++) {
        int ey = menu_entry_y(i);
        int eh = menu_label[i] ? MENU_ITEM_H : MENU_SEP_H;
        if (y >= ey && y < ey + eh) return menu_label[i] ? i : -1;
    }
    return -1;
}
static bool in_menu(int x, int y) {
    return x >= MX && x < MX + MW && y >= menu_top() && y < menu_top() + menu_height();
}

// ---- state ----
static int g_sel = 0;              // selected desktop icon
static int g_hov_icon = -1, g_hov_tb = -1;   // icon / taskbar button under the mouse
static bool g_hov_orb = false;
static bool g_menu = false;
static int g_msel = 0;             // highlighted menu entry
static int g_clock_h = 12, g_clock_m = 0;
static bool g_clock_pm = false;
static int g_date_m = 1, g_date_d = 1, g_date_y = 2026;

// ---- CMOS clock ----
static unsigned char cmos_read(unsigned char reg) {
    sh_outb(0x70, reg);
    return sh_inb(0x71);
}
// ---- time zone: the PC's built-in clock is kept in UTC; what XIE shows is UTC + the zone (+ 1 hour in summer time) ----
static int g_tz_min = 0, g_tz_dst = 0;
static bool leap_year(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int days_in_mon(int y, int m) { static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 }; return m == 2 && leap_year(y) ? 29 : dm[m - 1]; }
static int days_from_civil(int y, int m, int d) {            // days since 1970-01-01 (Howard Hinnant's algorithm, 32-bit safe)
    y -= m <= 2; int era = (y >= 0 ? y : y - 399) / 400; int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(int z, int* y, int* m, int* d) {
    z += 719468; int era = (z >= 0 ? z : z - 146096) / 146097; int doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; int yy = yoe + era * 400;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100); int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1; *m = mp + (mp < 10 ? 3 : -9); *y = yy + (*m <= 2);
}
static int minutes_of(int y, int mo, int d, int h, int mi) { return days_from_civil(y, mo, d) * 1440 + h * 60 + mi; }   // minutes since 1970 (fits in 32 bits until 2038+ ... see below)
static int sunday_on_or_after(int y, int m, int d) { int wd = (days_from_civil(y, m, d) + 4) % 7; if (wd < 0) wd += 7; return d + (7 - wd) % 7; }   // 1970-01-01 was a Thursday (4); 0 = Sunday
static bool dst_at_utc(int y, int mo, int d, int h, int mi) {      // is US summer time in force at this UTC moment?
    if (!g_tz_dst) return false;
    int now = minutes_of(y, mo, d, h, mi);
    int start = minutes_of(y, 3, sunday_on_or_after(y, 3, 8), 2, 0) - g_tz_min;            // 2nd Sunday of March, 02:00 local standard time
    int end = minutes_of(y, 11, sunday_on_or_after(y, 11, 1), 2, 0) - (g_tz_min + 60);     // 1st Sunday of November, 02:00 local summer time
    return now >= start && now < end;
}
static void utc_to_local(int* y, int* mo, int* d, int* h, int* mi) {
    int off = g_tz_min + (dst_at_utc(*y, *mo, *d, *h, *mi) ? 60 : 0);
    int tot = (*h) * 60 + (*mi) + off;                                 // minutes into the day, may fall outside 0..1439
    int dayshift = 0; while (tot < 0) { tot += 1440; dayshift--; } while (tot >= 1440) { tot -= 1440; dayshift++; }
    if (dayshift) civil_from_days(days_from_civil(*y, *mo, *d) + dayshift, y, mo, d);
    *h = tot / 60; *mi = tot % 60;
}
static void local_to_utc(int* y, int* mo, int* d, int* h, int* mi) {   // for "Set the clock": what the user typed is local time
    int ly = *y, lmo = *mo, ld = *d, lh = *h, lmi = *mi;
    for (int pass = 0; pass < 2; pass++) {                              // try without, then with, the summer-time hour
        int off = g_tz_min + (pass ? 60 : 0);
        int tot = lh * 60 + lmi - off; int dayshift = 0;
        while (tot < 0) { tot += 1440; dayshift--; } while (tot >= 1440) { tot -= 1440; dayshift++; }
        int uy = ly, um = lmo, ud = ld;
        if (dayshift) civil_from_days(days_from_civil(ly, lmo, ld) + dayshift, &uy, &um, &ud);
        bool dst = dst_at_utc(uy, um, ud, tot / 60, tot % 60);
        if (dst == (pass == 1)) { *y = uy; *mo = um; *d = ud; *h = tot / 60; *mi = tot % 60; return; }
    }
    int tot = lh * 60 + lmi - g_tz_min; int dayshift = 0; while (tot < 0) { tot += 1440; dayshift--; } while (tot >= 1440) { tot -= 1440; dayshift++; }
    *y = ly; *mo = lmo; *d = ld; if (dayshift) civil_from_days(days_from_civil(ly, lmo, ld) + dayshift, y, mo, d); *h = tot / 60; *mi = tot % 60;
}
static void update_clock();
void shell_set_timezone(int minutes_east, int dst) { g_tz_min = minutes_east; g_tz_dst = dst ? 1 : 0; update_clock(); }
static void update_clock() {
    int guard = 0;
    while ((cmos_read(0x0A) & 0x80) && guard < 100000) guard++;
    unsigned char b = cmos_read(0x0B);
    int h = cmos_read(4);
    int m = cmos_read(2);
    bool h24 = (b & 2) != 0;
    bool pmflag = false;
    if (!h24) { pmflag = (h & 0x80) != 0; h &= 0x7F; }
    if (!(b & 4)) {                     // BCD -> binary
        h = (h & 0x0F) + (h >> 4) * 10;
        m = (m & 0x0F) + (m >> 4) * 10;
    }
    if (h24) {
        pmflag = h >= 12;
        h = h % 12;
        if (h == 0) h = 12;
    } else if (h == 0) {
        h = 12;
    }
    g_clock_h = h; g_clock_m = m; g_clock_pm = pmflag;
    int dd = cmos_read(7), mo = cmos_read(8), yy = cmos_read(9);
    if (!(b & 4)) {
        dd = (dd & 0x0F) + (dd >> 4) * 10;
        mo = (mo & 0x0F) + (mo >> 4) * 10;
        yy = (yy & 0x0F) + (yy >> 4) * 10;
    }
    g_date_d = dd; g_date_m = mo; g_date_y = 2000 + yy;
    // the numbers above are UTC (what the PC's clock holds): turn them into the user's local time
    { int h24 = h % 12 + (pmflag ? 12 : 0), uy = g_date_y, um = mo, ud = dd, um2 = m;
      utc_to_local(&uy, &um, &ud, &h24, &um2);
      g_date_y = uy; g_date_m = um; g_date_d = ud; g_clock_m = um2; g_clock_pm = h24 >= 12; g_clock_h = h24 % 12 == 0 ? 12 : h24 % 12; }
}
void shell_today(int* y, int* mo, int* d) { *y = g_date_y; *mo = g_date_m; *d = g_date_d; }   // local date (Calendar)
void shell_datetime_utc(int* y, int* mo, int* d, int* h24, int* mi, int* sec) {      // the PC's clock as it is (UTC): for certificate checks
    int guard = 0; while ((cmos_read(0x0A) & 0x80) && guard < 100000) guard++;
    unsigned char b = cmos_read(0x0B);
    int vals[6] = { cmos_read(9), cmos_read(8), cmos_read(7), cmos_read(4), cmos_read(2), cmos_read(0) };
    bool pm = false; if (!(b & 2)) { pm = (vals[3] & 0x80) != 0; vals[3] &= 0x7F; }
    if (!(b & 4)) for (int i = 0; i < 6; i++) vals[i] = (vals[i] & 0x0F) + (vals[i] >> 4) * 10;
    if (!(b & 2)) { vals[3] %= 12; if (pm) vals[3] += 12; }
    *y = 2000 + vals[0]; *mo = vals[1]; *d = vals[2]; *h24 = vals[3]; *mi = vals[4]; *sec = vals[5];
}
void shell_set_datetime(int y, int mo, int d, int h24, int mi) {     // Settings > Date and Time: the user types LOCAL time; the PC's clock gets UTC
    local_to_utc(&y, &mo, &d, &h24, &mi);
    unsigned char b = cmos_read(0x0B);
    bool bin = (b & 4) != 0, h24mode = (b & 2) != 0;
    auto enc = [&](int v) -> unsigned char { return bin ? (unsigned char)v : (unsigned char)(((v / 10) << 4) | (v % 10)); };
    unsigned char hv;
    if (h24mode) hv = enc(h24);
    else { int h12 = h24 % 12; if (h12 == 0) h12 = 12; hv = (unsigned char)(enc(h12) | (h24 >= 12 ? 0x80 : 0)); }
    sh_outb(0x70, 0x0B); sh_outb(0x71, (unsigned char)(b | 0x80));        // stop the clock from updating while we write
    sh_outb(0x70, 0x00); sh_outb(0x71, enc(0));
    sh_outb(0x70, 0x02); sh_outb(0x71, enc(mi));
    sh_outb(0x70, 0x04); sh_outb(0x71, hv);
    sh_outb(0x70, 0x07); sh_outb(0x71, enc(d));
    sh_outb(0x70, 0x08); sh_outb(0x71, enc(mo));
    sh_outb(0x70, 0x09); sh_outb(0x71, enc(y % 100));
    sh_outb(0x70, 0x0B); sh_outb(0x71, b);
    update_clock();
}
void shell_datetime(int* y, int* mo, int* d, int* h24, int* mi, int* sec) {      // for the Clock app
    update_clock();
    *y = g_date_y; *mo = g_date_m; *d = g_date_d; *h24 = g_clock_h % 12 + (g_clock_pm ? 12 : 0); *mi = g_clock_m;
    unsigned char b = cmos_read(0x0B), v = cmos_read(0);
    if (!(b & 4)) v = (unsigned char)((v & 0x0F) + (v >> 4) * 10);
    *sec = v;
}
void fat_stamp_now() {                 // gives new files the current date and time (used by gfx_fat.cpp)
    update_clock();
    int h = g_clock_h % 12 + (g_clock_pm ? 12 : 0);
    fat_set_stamp((unsigned short)(((g_date_y - 1980) << 9) | (g_date_m << 5) | g_date_d), (unsigned short)((h << 11) | (g_clock_m << 5)));
}
static void date_string(char* out) {    // "12/15/2026", out needs 12 bytes
    int n = 0;
    if (g_date_m >= 10) out[n++] = '0' + g_date_m / 10;
    out[n++] = '0' + g_date_m % 10;
    out[n++] = '/';
    if (g_date_d >= 10) out[n++] = '0' + g_date_d / 10;
    out[n++] = '0' + g_date_d % 10;
    out[n++] = '/';
    out[n++] = '0' + (g_date_y / 1000) % 10;
    out[n++] = '0' + (g_date_y / 100) % 10;
    out[n++] = '0' + (g_date_y / 10) % 10;
    out[n++] = '0' + g_date_y % 10;
    out[n] = 0;
}
static void clock_string(char* out) {   // "h:mm AM", out needs 9 bytes
    int n = 0;
    if (g_clock_h >= 10) out[n++] = '0' + g_clock_h / 10;
    out[n++] = '0' + g_clock_h % 10;
    out[n++] = ':';
    out[n++] = '0' + g_clock_m / 10;
    out[n++] = '0' + g_clock_m % 10;
    out[n++] = ' ';
    out[n++] = g_clock_pm ? 'P' : 'A';
    out[n++] = 'M';
    out[n] = 0;
}

// ---- desktop ----
static void draw_dotted(int x, int y, int w, int h) {
    for (int i = 0; i < w; i += 2) { gfx_pixel(x + i, y, C_WHITE); gfx_pixel(x + i, y + h - 1, C_WHITE); }
    for (int j = 0; j < h; j += 2) { gfx_pixel(x, y + j, C_WHITE); gfx_pixel(x + w - 1, y + j, C_WHITE); }
}
static int str_len(const char* s) { int n = 0; while (s[n]) n++; return n; }

// Do two rectangles overlap?
static bool rects_hit(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by;
}

// Draws the wallpaper and the icons. Everything is clipped to the base clip anyway; the test below just skips icons
// that are completely outside the rectangle being repainted, which saves a lot of text drawing.
static void draw_desktop() {
    int rx, ry, rw, rh;
    gfx_get_base_clip(&rx, &ry, &rw, &rh);
    gfx_wallpaper_blit(0, 0, GFX_W, gfx_dark ? GFX_HT : TB_Y + ORB_UP);
    if (gfx_dark) return;                                            // Dark Pro: a clean desktop, apps are in the dock and the XIE menu
    for (int i = 0; i < ICON_COUNT; i++) {
        int cx = icon_x(i), cy = icon_y(i);
        if (!rects_hit(cx - 4, cy, CELL_W + 8, CELL_H, rx, ry, rw, rh)) continue;
        const char* lb = icon_label[i];
        int w = gfx_text_width(lb);
        int lx = cx + (CELL_W - w) / 2, ly = cy + 56;
        if (i == g_hov_icon && i != g_sel) {                           // faint glass hover box
            gfx_blend_gv(cx + 4, cy - 2, CELL_W - 8, 78, 0xCFE8FF, 0x9CC8F0, 55, 38, 4, 4);
            gfx_blend(cx + 5, cy - 1, CELL_W - 10, 1, 0xFFFFFF, 90);
        }
        if (i == g_sel) {                                              // glass selection box around icon + label
            gfx_blend_gv(cx + 4, cy - 2, CELL_W - 8, 78, 0xCFE8FF, 0x7FB8F0, 105, 75, 4, 4);
            gfx_blend(cx + 5, cy - 1, CELL_W - 10, 1, 0xFFFFFF, 150);
            gfx_blend(cx + 3, cy + 1, 1, 74, 0xDFF0FF, 140);
            gfx_blend(cx + CELL_W - 4, cy + 1, 1, 74, 0xDFF0FF, 140);
            gfx_blend(cx + 5, cy + 75, CELL_W - 10, 1, 0xDFF0FF, 140);
        }
        const VIcon* ic = icon_vicon(i);
        gfx_icon(cx + (CELL_W - 48) / 2, cy + 3, ic->pal, ic->p48, 48, 48);
        gfx_text_glow(lx, ly, lb, C_WHITE);
    }
}

// ---- taskbar ----
static const char* app_title(int a) {
    switch (a) {
    case GA_CALC: return gapp_calc.title;
    case GA_SYSINFO: return gapp_sysinfo.title;
    case GA_PAINT: return gapp_paint.title;
    case GA_NOTES: return gapp_notes.title;
    case GA_FILES: return gapp_files.title;
    case GA_EXPLORER: return gapp_explorer.title;
    case GA_NOTEPAD: return gapp_notepad.title;
    case GA_PICTURES: return gapp_pictures.title;
    case GA_CLOCK: return gapp_clock.title;
    case GA_TASKMGR: return gapp_taskmgr.title;
    case GA_CONTROL: return gapp_control.title;
    case GA_HELP: return gapp_help.title;
    case GA_CODE: return gapp_code.title;
    case GA_IMAGE: return gapp_image.title;
    case GA_VIDEO: return gapp_video.title;
    case GA_BROWSER: return gapp_browser.title;
    case GA_ASSIST: return gapp_assist.title;
    case GA_BEATS: return gapp_beats.title;
    case GA_UNITS: return gapp_units.title;
    case GA_CAL: return gapp_cal.title;
    case GA_TODO: return gapp_todo.title;
    case GA_PDF: return gapp_pdf.title;
    case GA_NETMON: return gapp_netmon.title;
    case GA_TERMINAL: return gapp_terminal.title;
    case GA_SNAKE: return gapp_snake.title;
    case GA_SETTINGS: return gapp_settings.title;
    case GA_MEDIA: return gapp_media.title;
    default: return gapp_mines.title;
    }
}
#define START_X 6
#define START_W 56
#define QL_X 82
#define QL_STEP 26
#define WB_X 172
#define TRAY_W 176
#define TRAY_X (GFX_W - TRAY_W - 14)


static void tb_sep(int x) {
    gfx_blend(x, TB_Y + 8, 1, 24, 0x000000, 110);
    gfx_blend(x + 1, TB_Y + 8, 1, 24, 0xFFFFFF, 70);
}
// geometry of window button i (n buttons total)
static void wbtn_geom(int i, int n, int* bx, int* bw) {
    int avail = TRAY_X - 6 - WB_X;
    int w = avail / (n > 0 ? n : 1) - 4;
    if (w > 170) w = 170;
    *bw = w;
    *bx = WB_X + i * (w + 4);
}
static void tray_speaker(int x, int y) {
    gfx_fill(x, y + 4, 3, 5, C_WHITE);
    for (int k = 0; k < 5; k++) gfx_vline(x + 3 + k, y + 4 - k, 5 + 2 * k, C_WHITE);
    for (int k = 0; k < 4; k++) { gfx_pixel(x + 10 + k / 2, y + 2 + k, 0xCFE8FF); gfx_pixel(x + 10 + k / 2, y + 11 - k, 0xCFE8FF); }
    for (int k = 0; k < 6; k++) { gfx_pixel(x + 13 + k / 3, y + k, 0xCFE8FF); gfx_pixel(x + 13 + k / 3, y + 13 - k, 0xCFE8FF); }
}
static void tray_network(int x, int y) {
    gfx_fill(x, y + 1, 9, 7, 0x9FE0FF); gfx_rect(x, y + 1, 9, 7, C_WHITE);
    gfx_fill(x + 5, y + 6, 9, 7, 0x3A98F0); gfx_rect(x + 5, y + 6, 9, 7, C_WHITE);
}
static void tray_battery(int x, int y) {
    gfx_rect(x, y + 3, 15, 8, C_WHITE); gfx_fill(x + 15, y + 5, 2, 4, C_WHITE);
    gfx_fill(x + 2, y + 5, 10, 4, 0x70F070);
}
static void draw_taskbar() {
    // glass bar
    gfx_blend_gv(0, TB_Y, GFX_W, TB_H, 0x3C628F, 0x08141F, 205, 238, 0, 0);
    gfx_blend(0, TB_Y + 1, GFX_W, TB_H / 2 - 1, 0xFFFFFF, 14);
    gfx_blend(0, TB_Y, GFX_W, 1, 0xFFFFFF, 150);
    gfx_blend(0, TB_Y + 1, GFX_W, 1, 0x000000, 70);
    tb_sep(QL_X - 12);
    const VIcon* ql[3] = { &vicon_notes, &vicon_files, &vicon_terminal };
    for (int k = 0; k < 3; k++) gfx_icon(QL_X + k * QL_STEP, TB_Y + 12, ql[k]->pal, ql[k]->p16, 16, 16);
    tb_sep(QL_X + 3 * QL_STEP - 4);
    // window buttons
    int n = gwin_count();
    for (int i = 0; i < n; i++) {
        int bx, bw;
        wbtn_geom(i, n, &bx, &bw);
        int a = gwin_app_at(i);
        bool front = gwin_is_front(i);
        int by = TB_Y + 5, bh = 31;
        gfx_blend_gv(bx, by, bw, bh, front ? 0xB4D8FA : 0x9CC0E6, front ? 0x3C74B4 : 0x1C3A60, front ? 170 : 85, front ? 190 : 120, 4, 4);
        gfx_blend(bx + 2, by + 1, bw - 4, bh / 2 - 1, 0xFFFFFF, front ? 28 : 14);
        if (i == g_hov_tb) {                                                           // hover: lighter glass + blue glow underneath
            gfx_blend_gv(bx, by, bw, bh, 0xDDEEFF, 0x6AAAE6, 70, 55, 4, 4);
            gfx_blend(bx + 6, by + bh - 4, bw - 12, 3, 0x7FD8FF, 110);
        } else if (front) gfx_blend(bx + 8, by + bh - 3, bw - 16, 2, 0x7FD8FF, 80);
        gfx_blend(bx + 3, by, bw - 6, 1, 0xFFFFFF, front ? 190 : 120);                 // outline: light top / sides, dark bottom
        gfx_blend(bx, by + 3, 1, bh - 6, 0xFFFFFF, front ? 150 : 90);
        gfx_blend(bx + bw - 1, by + 3, 1, bh - 6, 0xFFFFFF, front ? 150 : 90);
        gfx_blend(bx + 3, by + bh - 1, bw - 6, 1, 0x000000, 150);
        const VIcon* ic = gwin_icon(a);
        gfx_icon(bx + 9, by + 8, ic->pal, ic->p16, 16, 16);
        char buf[24];
        const char* t = gwin_title(a);
        int maxc = (bw - 36) / 8;
        if (maxc > 20) maxc = 20;
        int k = 0;
        while (t[k] && k < maxc) { buf[k] = t[k]; k++; }
        buf[k] = 0;
        gfx_text_glow(bx + 32, by + 7, buf, C_WHITE);
    }
    // tray: speaker, network, battery, clock + date, "show desktop" sliver
    tray_speaker(TRAY_X + 6, TB_Y + 13);
    tray_network(TRAY_X + 30, TB_Y + 13);
    tray_battery(TRAY_X + 52, TB_Y + 13);
    char cb[9];
    clock_string(cb);
    char db[12];
    date_string(db);
    int rx = TRAY_X + TRAY_W - 22;
    gfx_text_glow(rx - gfx_text_width(cb), TB_Y + 4, cb, C_WHITE);
    gfx_text_glow(rx - gfx_text_width(db), TB_Y + 20, db, 0xDCEBFA);
    gfx_blend_gv(GFX_W - 14, TB_Y + 2, 12, TB_H - 4, 0xFFFFFF, 0xFFFFFF, 90, 20, 0, 0);
    gfx_blend(GFX_W - 15, TB_Y + 2, 1, TB_H - 4, 0xFFFFFF, 120);
    // the Start orb (drawn last, it sticks out above the bar)
    if (g_hov_orb || g_menu) {                                                         // soft blue glow behind the orb
        for (int r = 34; r >= 28; r -= 2) gfx_blend(START_X + 28 - r, TB_Y + 20 - r / 2 - 2, 2 * r, r + 8, 0x7FD8FF, 8);
    }
    gfx_icon(START_X, TB_Y - 8, vi_orb_pal, (g_menu || g_hov_orb) ? vi_orb_lit_px : vi_orb_px, 56, 56);
}

// ---- start menu ----
static void power_glyph(int x, int y, bool restart) {       // 16x16 glass-style glyphs for Restart / Shut Down
    for (int dy = -7; dy <= 7; dy++)
        for (int dx = -7; dx <= 7; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 < 25 || d2 > 49) continue;
            if (!restart && dy < 0 && dx > -3 && dx < 3) continue;           // gap at the top for the power bar
            if (restart && dy < -1 && dx > 0 && dx < 5) continue;            // gap for the arrow head
            gfx_pixel(x + 8 + dx, y + 8 + dy, C_WHITE);
        }
    if (!restart) gfx_fill(x + 7, y, 2, 8, C_WHITE);
    else { gfx_fill(x + 8, y, 5, 2, C_WHITE); gfx_fill(x + 11, y, 2, 5, C_WHITE); }
}
static void draw_menu() {
    int top = menu_top(), h = menu_height();
    gfx_blend_gv(MX, top, MW, h, 0x2C5282, 0x0A1A30, 215, 238, 5, 5);
    gfx_blend(MX + 3, top + 1, MW - 6, 40, 0xFFFFFF, 16);
    gfx_blend(MX + 4, top, MW - 8, 1, 0xFFFFFF, 170);
    gfx_blend(MX + 3, top + h - 1, MW - 6, 1, 0x000000, 160);
    gfx_blend(MX, top + 3, 1, h - 6, 0xFFFFFF, 90);
    gfx_blend(MX + MW - 1, top + 3, 1, h - 6, 0xFFFFFF, 90);
    // header: dino + name
    gfx_sprite_scaled(MX + 14, top + 8, logo_dino, 20, 16, 2);
    gfx_text_glow(MX + 62, top + 15, os_name, C_WHITE);
    gfx_blend(MX + 10, top + 50, MW - 20, 1, 0xFFFFFF, 60);
    for (int i = 0; i < MENU_N; i++) {
        int ey = menu_entry_y(i);
        int ex = MX + 6;
        int ew = MW - 12;
        if (!menu_label[i]) {
            gfx_blend(ex + 6, ey + 4, ew - 12, 1, 0x000000, 100);
            gfx_blend(ex + 6, ey + 5, ew - 12, 1, 0xFFFFFF, 60);
            continue;
        }
        bool hot = (i == g_msel);
        if (hot) {
            gfx_blend_gv(ex, ey + 1, ew, MENU_ITEM_H - 2, 0xC4E6FF, 0x4C9CE2, 175, 150, 4, 4);
            gfx_blend(ex + 2, ey + 2, ew - 4, MENU_ITEM_H / 2 - 3, 0xFFFFFF, 34);
            gfx_blend(ex + 3, ey + 1, ew - 6, 1, 0xFFFFFF, 200);
            gfx_blend(ex + 3, ey + MENU_ITEM_H - 2, ew - 6, 1, 0xFFFFFF, 120);
        }
        const VIcon* ic = menu_vicon(i);
        if (ic) gfx_icon(ex + 12, ey + 7, ic->pal, ic->p16, 16, 16);
        else power_glyph(ex + 12, ey + 7, i == 27);
        gfx_text_glow(ex + 40, ey + 7, menu_label[i], C_WHITE);
    }
}


// ================= Dark Pro: top status bar, left dock, flat menu =================
#define BAR_H 40
#define DOCK_W 60
#define DK_BG 0x0B0D10
#define DK_LINE 0x1C2127
#define DK_TXT 0xC8CDD4
#define DK_DIM 0x8A939E
static int g_hov_dock = -1;                 // dock button under the mouse (see dock_at)
static bool g_hov_xie = false;
static const int dock_app[7] = { GA_TERMINAL, GA_EXPLORER, GA_CODE, GA_BROWSER, GA_ASSIST, GA_BEATS, GA_CONTROL };
static int win_index_of(int app) { int n = gwin_count(); for (int i = 0; i < n; i++) if (gwin_app_at(i) == app) return i; return -1; }
static int dock_y(int k) { return k == 6 ? GFX_HT - 52 : 52 + k * 48; }
// which dock button is at (x,y)? 0..6 launchers / settings, 100+k = the k-th extra open window, -1 none
static int dock_extra_app(int k) {          // k-th open window that has no launcher of its own, or -1
    int n = gwin_count(), seen = 0;
    for (int i = 0; i < n; i++) { int a = gwin_app_at(i), is = 0; for (int j = 0; j < 7; j++) if (dock_app[j] == a) is = 1; if (!is) { if (seen == k) return a; seen++; } }
    return -1;
}
static int dock_at(int x, int y) {
    if (x < 8 || x >= 52 || y < BAR_H) return -1;
    for (int k = 0; k < 7; k++) if (y >= dock_y(k) && y < dock_y(k) + 40) return k;
    for (int k = 0; k < 8; k++) { int yy = 52 + 6 * 48 + 14 + k * 48; if (yy + 40 > GFX_HT - 64) break; if (y >= yy && y < yy + 40 && dock_extra_app(k) >= 0) return 100 + k; }
    return -1;
}
static void dk_ln(int x0, int y0, int x1, int y1, unsigned int col) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0, sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) { gfx_pixel(x0, y0, col); if (x0 == x1 && y0 == y1) break; int e2 = 2 * e; if (e2 >= dy) { e += dy; x0 += sx; } if (e2 <= dx) { e += dx; y0 += sy; } }
}
static void dk_ring(int cx, int cy, int r, unsigned int col) {
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) { int d = x * x + y * y; if (d <= r * r + r && d >= r * r - r) gfx_pixel(cx + x, cy + y, col); }
}
static void dk_glyph(int k, int cx, int cy, unsigned int col) {      // quiet flat line icons, drawn in code
    if (k == 0) {                                                    // terminal
        gfx_rect(cx - 10, cy - 8, 20, 16, col); dk_ln(cx - 6, cy - 3, cx - 3, cy, col); dk_ln(cx - 3, cy, cx - 6, cy + 3, col); gfx_hline(cx, cy + 3, 6, col);
    } else if (k == 1) {                                             // folder
        gfx_rect(cx - 10, cy - 8, 8, 4, col); gfx_rect(cx - 10, cy - 5, 20, 13, col);
    } else if (k == 2) {                                             // code  </>
        dk_ln(cx - 3, cy - 5, cx - 8, cy, col); dk_ln(cx - 8, cy, cx - 3, cy + 5, col);
        dk_ln(cx + 3, cy - 5, cx + 8, cy, col); dk_ln(cx + 8, cy, cx + 3, cy + 5, col); dk_ln(cx + 2, cy - 7, cx - 2, cy + 7, col);
    } else if (k == 3) {                                             // browser (globe)
        dk_ring(cx, cy, 9, col); gfx_hline(cx - 9, cy, 19, col); gfx_vline(cx, cy - 9, 19, col);
        for (int y = -9; y <= 9; y++) for (int x = -9; x <= 9; x++) { int d = x * x * 81 + y * y * 16 - 1296; if (d > -110 && d < 110) gfx_pixel(cx + x, cy + y, col); }
    } else if (k == 4) {                                             // shield
        static const signed char hw[17] = { 9, 9, 9, 9, 9, 9, 9, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
        gfx_hline(cx - 9, cy - 9, 19, col);
        for (int r = 1; r < 17; r++) { gfx_pixel(cx - hw[r], cy - 9 + r, col); gfx_pixel(cx + hw[r], cy - 9 + r, col); if (r == 16) gfx_pixel(cx, cy - 9 + r, col); }
    } else if (k == 5) {                                             // beats: three bars
        gfx_fill(cx - 8, cy, 4, 8, col); gfx_fill(cx - 2, cy - 8, 4, 16, col); gfx_fill(cx + 4, cy - 4, 4, 12, col);
    } else {                                                         // gear
        static const signed char t[8][2] = { {0,-9}, {6,-6}, {9,0}, {6,6}, {0,9}, {-6,6}, {-9,0}, {-6,-6} };
        dk_ring(cx, cy, 6, col); dk_ring(cx, cy, 2, col);
        for (int i = 0; i < 8; i++) gfx_fill(cx + t[i][0] - 1, cy + t[i][1] - 1, 3, 3, col);
    }
}

// ---- top bar drop-down menus: File / View / Tools ----
#define ACT_CLOSE_FRONT 300
#define ACT_LOOK_AERO   301
#define ACT_NEXT_WALL   302
#define ACT_REFRESH     303
struct DdItem { const char* label; int action; };
static const DdItem dd_file[] = { { "New note", 100 + GA_NOTEPAD }, { "Open Files", 100 + GA_EXPLORER }, { "Close window", ACT_CLOSE_FRONT }, { 0, 0 } };
static const DdItem dd_view[] = { { "Refresh screen", ACT_REFRESH }, { 0, 0 } };
static const DdItem dd_tools[] = { { "Terminal", 100 + GA_TERMINAL }, { "Assistant", 100 + GA_ASSIST }, { "Task Manager", 100 + GA_TASKMGR }, { "Network", 100 + GA_NETMON }, { "Settings", 100 + GA_CONTROL }, { 0, 0 } };
static const DdItem* const dd_list[3] = { dd_file, dd_view, dd_tools };
static const char* const dd_name[3] = { "File", "View", "Tools" };
static const int dd_x[3] = { 76, 124, 180 };
static int g_dd = -1, g_ddsel = -1;
#define DD_W 180
#define DD_ITEM_H 28
static int dd_count(int d) { int n = 0; while (dd_list[d][n].label) n++; return n; }
static int dd_height(int d) { return dd_count(d) * DD_ITEM_H + 10; }
static void dd_damage() { if (g_dd >= 0) gwin_damage_rect(dd_x[g_dd] - 4, BAR_H, DD_W + 8, dd_height(g_dd) + 4); gwin_damage_rect(60, 0, 200, BAR_H); }
static int dd_title_at(int x, int y) { if (y >= BAR_H) return -1; for (int d = 0; d < 3; d++) if (x >= dd_x[d] - 8 && x < dd_x[d] + gfx_text_width(dd_name[d]) + 8) return d; return -1; }
static int dd_item_at(int x, int y) {         // item index in the open drop-down, or -1
    if (g_dd < 0) return -1;
    int ox = dd_x[g_dd] - 8, oy = BAR_H + 4;
    if (x < ox || x >= ox + DD_W || y < oy + 5) return -1;
    int i = (y - oy - 5) / DD_ITEM_H;
    return i < dd_count(g_dd) ? i : -1;
}
static void draw_dropdown() {
    if (g_dd < 0) return;
    int ox = dd_x[g_dd] - 8, oy = BAR_H + 4, h = dd_height(g_dd);
    gfx_fill(ox, oy, DD_W, h, 0x0E1114); gfx_rect(ox, oy, DD_W, h, 0x2A323A);
    for (int i = 0; i < dd_count(g_dd); i++) {
        int y = oy + 5 + i * DD_ITEM_H;
        if (i == g_ddsel) { gfx_fill(ox + 4, y, DD_W - 8, DD_ITEM_H - 2, 0x1A2026); gfx_fill(ox + 4, y + 4, 2, DD_ITEM_H - 10, DK_TXT); }
        gfx_text(ox + 16, y + 5, dd_list[g_dd][i].label, i == g_ddsel ? 0xE6E9ED : DK_TXT, -1);
    }
}
// ---- screenshots: Print Screen saves the whole screen as /Pictures/Screenshot-001.bmp (002, 003 ...) ----
static char g_notice[48];                // a short message in the middle of the top bar
static unsigned int g_notice_until = 0;
static void notice(const char* s) {
    int i = 0; for (; s[i] && i < 47; i++) g_notice[i] = s[i]; g_notice[i] = 0;
    g_notice_until = ticks + 300;        // 3 seconds
    gwin_damage_rect(400, 0, 640, BAR_H);
}
static void screenshot() {
    if (!fat_ok()) { notice("Screenshot: no data drive"); return; }
    FatEntry pics;
    if (!fat_resolve("/Pictures", &pics)) { unsigned int c; if (!fat_mkdir(fat_root(), "Pictures", &c) || !fat_resolve("/Pictures", &pics)) { notice("Screenshot: no Pictures folder"); return; } }
    char name[24] = "Screenshot-000.bmp";
    FatEntry e; int k = 1;
    for (; k < 1000; k++) {                  // the first free number
        name[11] = (char)('0' + k / 100); name[12] = (char)('0' + (k / 10) % 10); name[13] = (char)('0' + k % 10);
        if (!fat_find(pics.cluster, name, &e)) break;
    }
    if (k == 1000) { notice("Screenshot: 999 already, delete some"); return; }
    // BMP: 54 bytes of header, then the rows from the BOTTOM up, 3 bytes per pixel (blue, green, red)
    static unsigned char hdr[54], row[GFX_W * 3];
    for (int i = 0; i < 54; i++) hdr[i] = 0;
    unsigned int data = GFX_W * 3 * GFX_HT, total = 54 + data;
    hdr[0] = 'B'; hdr[1] = 'M';
    for (int i = 0; i < 4; i++) { hdr[2 + i] = (unsigned char)(total >> (8 * i)); hdr[34 + i] = (unsigned char)(data >> (8 * i)); }
    hdr[10] = 54; hdr[14] = 40;                                   // where the pixels start; size of the info part
    hdr[18] = GFX_W & 255; hdr[19] = GFX_W >> 8; hdr[22] = GFX_HT & 255; hdr[23] = GFX_HT >> 8;
    hdr[26] = 1; hdr[28] = 24;                                    // 1 plane, 24 bits per pixel
    FatWriter w;
    if (!fat_wopen(pics.cluster, name, &w) || !fat_wwrite(&w, hdr, 54)) { notice("Screenshot: could not save"); return; }
    bool ok = true;
    for (int y = GFX_HT - 1; y >= 0 && ok; y--) {
        for (int x = 0; x < GFX_W; x++) { unsigned int c = gfx_getpixel(x, y); row[x * 3] = (unsigned char)c; row[x * 3 + 1] = (unsigned char)(c >> 8); row[x * 3 + 2] = (unsigned char)(c >> 16); }
        ok = fat_wwrite(&w, row, sizeof(row));
    }
    if (!fat_wclose(&w) || !ok) { notice("Screenshot: the drive is full?"); return; }
    char msg[48] = "Saved /Pictures/"; int n = 16; for (int i = 0; name[i]; i++) msg[n++] = name[i]; msg[n] = 0;
    notice(msg);
}

static void draw_topbar() {
    gfx_fill(0, 0, GFX_W, BAR_H, DK_BG);
    gfx_fill(0, BAR_H - 1, GFX_W, 1, DK_LINE);
    if (g_menu || g_hov_xie) gfx_fill(8, 6, 48, 28, 0x1A2026);
    if (g_notice[0] && (int)(ticks - g_notice_until) < 0) gfx_text(720 - gfx_text_width(g_notice) / 2, 12, g_notice, 0x8FD18F, -1);
    gfx_text_bold(18, 12, "XIE", DK_TXT, -1);
    for (int d = 0; d < 3; d++) {
        if (g_dd == d) gfx_fill(dd_x[d] - 8, 6, gfx_text_width(dd_name[d]) + 16, 28, 0x1A2026);
        gfx_text(dd_x[d], 12, dd_name[d], g_dd == d ? 0xE6E9ED : DK_DIM, -1);
    }
    // right side, from the right: user, clock, network, VPN, firewall
    char usr[17]; int un = 0; for (; un < 16 && gdlg_user[un]; un++) { char ch = gdlg_user[un]; usr[un] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch; } usr[un] = 0;
    char clk[8]; int h24 = (g_clock_h % 12) + (g_clock_pm ? 12 : 0);
    clk[0] = (char)('0' + h24 / 10); clk[1] = (char)('0' + h24 % 10); clk[2] = ':'; clk[3] = (char)('0' + g_clock_m / 10); clk[4] = (char)('0' + g_clock_m % 10); clk[5] = 0;
    char net[32] = "eth0 none";
    if (net_up()) { char ip[16]; net_ip_text(net_ip(), ip); int n = 0; const char* p = "eth0 "; while (*p) net[n++] = *p++; for (int i = 0; ip[i] && n < 30; i++) net[n++] = ip[i]; net[n] = 0; }
    else if (net_present()) { const char* p = "eth0 no link"; int n = 0; while (*p) { net[n] = *p++; n++; } net[n] = 0; }
    if (net_killed()) { const char* p = "network OFF"; int n = 0; while (*p) net[n++] = *p++; net[n] = 0; }
    bool fw = net_present();
    int x = GFX_W - 18;
    x -= gfx_text_width(usr); gfx_text_bold(x, 12, usr, DK_TXT, -1); x -= 22;
    x -= gfx_text_width(clk); gfx_text_bold(x, 12, clk, 0xE6E9ED, -1); x -= 24;
    x -= gfx_text_width(net); gfx_text(x, 12, net, net_killed() ? 0xE07A6A : DK_DIM, -1); g_net_x = x - 6; g_net_w = gfx_text_width(net) + 12; x -= 24;
    x -= gfx_text_width("VPN OFF"); gfx_text(x, 12, "VPN OFF", 0x5F6872, -1); x -= 24;
    const char* fwt = fw ? "FIREWALL ON" : "FIREWALL n/a";
    x -= gfx_text_width(fwt); gfx_text(x, 12, fwt, fw ? DK_TXT : DK_DIM, -1);
    gfx_fill(x - 14, 17, 6, 6, fw ? 0xC8CDD4 : 0x4A525B);
}
static void draw_dock() {
    gfx_fill(0, BAR_H, DOCK_W, GFX_HT - BAR_H, DK_BG);
    gfx_fill(DOCK_W - 1, BAR_H, 1, GFX_HT - BAR_H, DK_LINE);
    int nl = 7;
    for (int k = 0; k < nl; k++) {
        int y = dock_y(k), a = dock_app[k], wi = win_index_of(a);
        bool front = wi >= 0 && gwin_is_front(wi);
        if (g_hov_dock == k) gfx_fill(10, y, 40, 40, 0x161B21);
        if (front) gfx_rect(10, y, 40, 40, DK_TXT);
        else if (wi >= 0) gfx_fill(3, y + 17, 3, 6, DK_DIM);
        dk_glyph(k, 30, y + 20, (front || g_hov_dock == k) ? 0xE6E9ED : DK_DIM);
    }
    gfx_fill(18, 52 + 6 * 48 + 4, 24, 1, DK_LINE);
    for (int k = 0; k < 8; k++) {
        int yy = 52 + 6 * 48 + 14 + k * 48; if (yy + 40 > GFX_HT - 64) break;
        int a = dock_extra_app(k); if (a < 0) break;
        int wi = win_index_of(a); bool front = wi >= 0 && gwin_is_front(wi);
        if (g_hov_dock == 100 + k) gfx_fill(10, yy, 40, 40, 0x161B21);
        if (front) gfx_rect(10, yy, 40, 40, DK_TXT); else gfx_fill(3, yy + 17, 3, 6, DK_DIM);
        const VIcon* ic = gwin_icon(a); gfx_icon(22, yy + 12, ic->pal, ic->p16, 16, 16);
    }
}
static void draw_menu_dark() {
    int top = menu_top(), h = menu_height();
    gfx_fill(MX, top, MW, h, 0x0E1114);
    gfx_rect(MX, top, MW, h, 0x2A323A);
    gfx_text_bold(MX + 18, top + 15, os_name, DK_TXT, -1);
    gfx_fill(MX + 10, top + 50, MW - 20, 1, DK_LINE);
    for (int i = 0; i < MENU_N; i++) {
        int ey = menu_entry_y(i), ex = MX + 6, ew = MW - 12;
        if (!menu_label[i]) { gfx_fill(ex + 6, ey + 4, ew - 12, 1, DK_LINE); continue; }
        if (i == g_msel) { gfx_fill(ex, ey + 1, ew, MENU_ITEM_H - 2, 0x1A2026); gfx_fill(ex, ey + 4, 2, MENU_ITEM_H - 8, DK_TXT); }
        const VIcon* ic = menu_vicon(i);
        if (ic) gfx_icon(ex + 12, ey + 7, ic->pal, ic->p16, 16, 16); else power_glyph(ex + 12, ey + 7, i == 27);
        gfx_text(ex + 40, ey + 7, menu_label[i], i == g_msel ? 0xE6E9ED : DK_TXT, -1);
    }
}

// Repaint ONLY the screen rectangle (x,y,w,h): everything is drawn back-to-front (wallpaper, icons, windows,
// taskbar, Start menu) but the base clip makes every drawing call ignore pixels outside the rectangle.
// Then only that rectangle is copied to the screen.
static void paint_region(int x, int y, int w, int h) {
    gfx_set_base_clip(x, y, w, h);
    draw_desktop();
    gwin_draw_all();
    if (gfx_dark) {
        if (rects_hit(0, 0, GFX_W, BAR_H, x, y, w, h)) draw_topbar();
        if (rects_hit(0, BAR_H, DOCK_W, GFX_HT - BAR_H, x, y, w, h)) draw_dock();
        if (g_menu && rects_hit(MX, menu_top(), MW, menu_height(), x, y, w, h)) draw_menu_dark();
        if (g_dd >= 0 && rects_hit(dd_x[g_dd] - 8, BAR_H, DD_W, dd_height(g_dd) + 8, x, y, w, h)) draw_dropdown();
    } else {
    if (rects_hit(0, TB_Y - ORB_UP, GFX_W, TB_H + ORB_UP, x, y, w, h)) draw_taskbar();
    if (g_menu && rects_hit(MX, menu_top(), MW, menu_height(), x, y, w, h)) draw_menu();
    }
    gfx_reset_base_clip();
    gfx_flip_rect(x, y, w, h);
}

// Public: ask for the whole screen to be repainted at the next opportunity (simple, always correct).
void request_full_repaint() { gwin_damage_all(); }

static unsigned int g_last_paint = 0;       // tick of the last repaint (used to limit the repaint rate while dragging)

// Repaint everything that is marked dirty. Returns true if something was painted.
// force = false: do nothing if we painted less than 2 ticks (20 ms) ago (the caller retries on the next wake-up).
static bool flush_paint(bool force) {
    if (!gwin_has_damage()) return false;
    if (!force && ticks - g_last_paint < 2) return false;
    int rx[8], ry[8], rw[8], rh[8];
    int n = 0;
    long area = 0;
    while (n < 8 && gwin_take_damage(&rx[n], &ry[n], &rw[n], &rh[n])) { area += (long)rw[n] * rh[n]; n++; }
    int fx, fy, fw, fh;
    while (gwin_take_damage(&fx, &fy, &fw, &fh)) {   // (cannot happen with the current list size, but stay safe)
        area = (long)GFX_W * GFX_HT; n = 1; rx[0] = 0; ry[0] = 0; rw[0] = GFX_W; rh[0] = GFX_HT;
    }
    if (area * 10 > (long)GFX_W * GFX_HT * 6) {              // more than 60% of the screen: one full repaint is cheaper
        n = 1; rx[0] = 0; ry[0] = 0; rw[0] = GFX_W; rh[0] = GFX_HT;
    }
    for (int i = 0; i < n; i++) paint_region(rx[i], ry[i], rw[i], rh[i]);
    gfx_cursor_set(mouse_x, mouse_y);
    g_last_paint = ticks;
    return true;
}
static void refresh() {          // full repaint right now (used before text apps / dialogs take over the screen)
    gwin_damage_all();
    flush_paint(true);
}

// ---- small repaint helpers ----
// (the selection box around a long label sticks out of the 90 px cell by 2 px on each side, so damage a wider area)
static void damage_icon(int i) { gwin_damage_rect(icon_x(i) - 4, icon_y(i) - 3, CELL_W + 8, CELL_H + 3); }
static void damage_menu() {      // the menu rectangle and the Start button (opening/closing the menu changes both)
    gwin_damage_rect(MX, menu_top(), MW, menu_height());
    gwin_damage_rect(0, TB_Y - ORB_UP, 80, TB_H + ORB_UP);
    gwin_damage_rect(0, 0, 80, BAR_H);
}
// Repaint just the menu entries a and b (highlight moved). The menu is opaque, so drawing it clipped to one entry is enough.
static void menu_refresh_entry(int i) {
    if (i < 0 || i >= MENU_N) return;
    int ey = menu_entry_y(i);
    int eh = menu_label[i] ? MENU_ITEM_H : MENU_SEP_H;
    gwin_damage_rect(MX, ey, MW, eh);        // the menu is glass, so the entry is repainted together with what is behind it
}
static void menu_select(int it) {
    if (it == g_msel) return;
    int old = g_msel;
    g_msel = it;
    menu_refresh_entry(old);
    menu_refresh_entry(it);
}

// ---- actions ----
static void do_power(int mode) {
    int r = gdlg_shutdown(mode);
    if (r == 0) { gdlg_shutdown_screen(); power_off(); }
    else if (r == 1) { gdlg_restart_screen(); reboot_now(); }
}
static void do_action(Terminal& term, int a) {
    if (a < 0) return;
    if (a < 100) {
        open_app(term, a);
    } else if (a < 200) {
        gwin_open(a - 100);
    } else if (a == ACT_CLOSE_FRONT) {
        for (int i = 0, n = gwin_count(); i < n; i++) if (gwin_is_front(i)) { gwin_close(gwin_app_at(i)); break; }
    } else if (a == ACT_REFRESH) {
        gwin_damage_all();
    } else if (a == ACT_LOOK_AERO) {
        gfx_dark = false; g_cfg.dark = 0; if (g_cfg.wp_preset != 6) gfx_wallpaper_set_preset(g_cfg.wp_preset); cfg_save(); gwin_damage_all();
    } else if (a == ACT_NEXT_WALL) {
        if (g_cfg.wp_preset == 6) g_cfg.wp_preset = 0; else g_cfg.wp_preset = (g_cfg.wp_preset + 1) % 6;
        gfx_wallpaper_set_preset(g_cfg.wp_preset); cfg_save(); gwin_damage_all();
    } else if (a == ACT_RESTART) {
        do_power(1);
    } else if (a == ACT_SHUTDOWN) {
        do_power(0);
    }
}
static int icon_at(int x, int y) {
    for (int i = 0; i < ICON_COUNT; i++) {
        int cx = icon_x(i), cy = icon_y(i);
        if (x >= cx && x < cx + CELL_W && y >= cy && y < cy + CELL_HIT) return i;
    }
    return -1;
}
static void menu_move(int dir) {
    int i = g_msel;
    for (int k = 0; k < MENU_N; k++) {
        i = (i + dir + MENU_N) % MENU_N;
        if (menu_label[i]) break;
    }
    menu_select(i);
}

// hover glow: desktop icons, taskbar window buttons, the Start orb
static void update_hover(int mx, int my) {
    if (gfx_dark) {
        int hd = dock_at(mx, my); bool hx = !g_menu && mx >= 8 && mx < 56 && my < BAR_H;
        if (hd != g_hov_dock) { g_hov_dock = hd; gwin_damage_rect(0, BAR_H, DOCK_W, GFX_HT - BAR_H); }
        if (hx != g_hov_xie) { g_hov_xie = hx; gwin_damage_rect(0, 0, 80, BAR_H); }
        return;
    }
    int hi = -1, ht = -1;
    bool ho = my >= TB_Y - 8 && (mx - (START_X + 28)) * (mx - (START_X + 28)) + (my - (TB_Y + 20)) * (my - (TB_Y + 20)) < 28 * 28;
    if (!g_menu && !ho) {
        if (my >= TB_Y) {
            int n = gwin_count();
            for (int i = 0; i < n; i++) { int bx, bw; wbtn_geom(i, n, &bx, &bw); if (mx >= bx && mx < bx + bw) { ht = i; break; } }
        } else if (!gwin_hit(mx, my)) hi = icon_at(mx, my);
    }
    if (hi != g_hov_icon) { int o = g_hov_icon; g_hov_icon = hi; if (o >= 0) damage_icon(o); if (hi >= 0) damage_icon(hi); }
    if (ht != g_hov_tb || ho != g_hov_orb) {
        g_hov_tb = ht; g_hov_orb = ho;
        gwin_damage_rect(0, TB_Y - ORB_UP, TRAY_X, TB_H + ORB_UP);
    }
}

// ---- main loop ----
// How it works now: every event handler only MARKS what changed (gwin_damage_rect / damage_icon / damage_menu ...).
// flush_paint() then repaints just those rectangles. While a window is being dragged, repaints happen at most
// every 2 ticks (20 ms); mouse moves that arrive in between are merged: the kernel only keeps ONE "mouse moved" flag
// and the latest mouse_x/mouse_y, so a slow repaint never builds up a backlog of old positions.
void gfx_shell_main(Terminal& term) {
    unsigned int last_click_tick = 0;
    unsigned int last_sec = 0;          // which second (ticks / 100) we last did the once-a-second work in
    int last_click_icon = -1;
    net_init();                         // network card (if any) + DHCP in the background; never blocks
    if (!fat_ok()) fat_mount();         // the data drive (FAT32); if there is none the system still works without files
    gfx_cursor_show(true);
    gfx_wallpaper_make();
    update_clock();
    gwin_damage_all();
    flush_paint(true);
    while (true) {
        mouse_listening = true;
        wake_on_second = true;
        // normally wake once a second (or faster when a text app needs it); if a repaint is waiting for its 2-tick
        // delay, wake after one tick to do it
        wake_every_ticks = gwin_has_damage() ? 1 : ((textwin_fast() || audio_playing()) ? 5 : (net_present() ? 20 : 100));   // 5 wake-ups/s keep the network card serviced
        char c = read_key();
        if (c == 19) { screenshot(); c = 0; }                // Print Screen
        if (g_notice[0] && (int)(ticks - g_notice_until) >= 0) { g_notice[0] = 0; gwin_damage_rect(400, 0, 640, BAR_H); }
        wake_on_second = false;
        mouse_listening = false;
        audio_pump();                   // keep the sound card's buffer full (does nothing when no music plays)
        net_poll();                     // handle network packets + timers (does nothing without a card)
        media_fast();                   // visualizer / seek bar animation and 'next song'
        int mx = mouse_x, my = mouse_y;
        int action = -1;
        bool force = true;              // false for mouse moves and timer wake-ups: those may be rate limited

        if (c == 7) {
            force = false;
            textwin_pump_all();
            audio_pump();
            if (ticks / 100 != last_sec) {
                last_sec = ticks / 100;
                int oh = g_clock_h, om = g_clock_m; bool op = g_clock_pm;
                update_clock();
                if (oh != g_clock_h || om != g_clock_m || op != g_clock_pm)
                    { gwin_damage_rect(TRAY_X, TB_Y, TRAY_W + 14, TB_H); gwin_damage_rect(0, 0, GFX_W, BAR_H); }     // only the clock changed: repaint the tray / top bar
                gwin_tick();                                             // marks the windows that want a repaint
                r3_assist_bg();                                          // reminders fire even when the Assistant window is closed (its box keeps running, see gapp_r3_apps.cpp)
            }
            if (textwin_take_dirty()) gwin_damage_text_windows();
        } else if (c == 6) {
            force = false;
            gfx_cursor_set(mx, my);
            if (g_dd >= 0) { int it = dd_item_at(mx, my); if (it != g_ddsel) { g_ddsel = it; dd_damage(); } }
            if (g_menu) {
                int it = menu_hit(mx, my);
                if (it != -1 && it != g_msel) menu_select(it);
            } else if (gwin_count() > 0) {
                gwin_move(mx, my, mouse_prev_left);
            }
            update_hover(mx, my);
        } else if (c == 20) {
            gwin_release(mx, my);
        } else if (c == 21) {
            action = 100 + GA_TERMINAL;                                       // Ctrl+Alt+T
        } else if (c == 22) {                                                 // Ctrl+Alt+M
            if (g_menu) { g_menu = false; damage_menu(); } else { g_menu = true; g_msel = 0; damage_menu(); }
        } else if (c == 23) {                                                 // Alt+F4
            for (int i = 0, n = gwin_count(); i < n; i++) if (gwin_is_front(i)) { gwin_close(gwin_app_at(i)); break; }
            gwin_damage_all();
        } else if (c == 5 && my < BAR_H && g_net_w > 0 && mx >= g_net_x && mx < g_net_x + g_net_w) {   // the network address in the top bar
            if (g_menu) { g_menu = false; damage_menu(); }
            if (g_dd >= 0) { dd_damage(); g_dd = -1; }
            action = 100 + GA_NETMON;
        } else if (c == 5 && gfx_dark && (g_dd >= 0 || dd_title_at(mx, my) >= 0)) {
            int it = dd_item_at(mx, my), d = dd_title_at(mx, my), old = g_dd;
            if (g_dd >= 0 && it >= 0) { action = dd_list[g_dd][it].action; }
            if (g_dd >= 0) dd_damage();
            g_dd = (it < 0 && d >= 0 && d != old) ? d : -1; g_ddsel = -1; if (g_menu) { g_menu = false; damage_menu(); }
            if (g_dd >= 0) dd_damage();
        } else if (c == 5) {
            if (g_menu) {
                int it = menu_hit(mx, my);
                damage_menu();
                if (it != -1) { g_menu = false; action = menu_action[it]; }
                else if (in_menu(mx, my)) { /* banner or separator: stay open */ }
                else { g_menu = false; }
            } else if (gfx_dark && mx < DOCK_W && my >= BAR_H && dock_at(mx, my) != -1) {
                int d = dock_at(mx, my), a = d >= 100 ? dock_extra_app(d - 100) : dock_app[d];
                int wi = win_index_of(a);
                if (wi >= 0) gwin_focus(wi); else action = 100 + a;
                gwin_damage_rect(0, BAR_H, DOCK_W, GFX_HT - BAR_H);
            } else if (gfx_dark && my < BAR_H) {
                if (mx >= 8 && mx < 56) { g_menu = true; g_msel = 0; damage_menu(); }
            } else if (!gfx_dark && my >= TB_Y - 8 && (mx - (START_X + 28)) * (mx - (START_X + 28)) + (my - (TB_Y + 20)) * (my - (TB_Y + 20)) < 28 * 28) {
                g_menu = true; g_msel = 0;                      // clicked the orb
                damage_menu();
            } else if (!gfx_dark && my >= TB_Y) {
                if (mx >= QL_X && mx < QL_X + 3 * QL_STEP) {
                    int q = (mx - QL_X) / QL_STEP;
                    if (q == 0) action = 100 + GA_NOTEPAD;
                    else if (q == 1) action = 100 + GA_EXPLORER;
                    else if (q == 2) action = 100 + GA_TERMINAL;
                } else {
                    int n = gwin_count();
                    for (int i = 0; i < n; i++) {
                        int bx, bw;
                        wbtn_geom(i, n, &bx, &bw);
                        if (mx >= bx && mx < bx + bw) { gwin_focus(i); break; }
                    }
                }
            } else if (gwin_hit(mx, my)) {
                gwin_click(mx, my);
            } else if (gfx_dark) {
                /* empty desktop in Dark Pro: nothing to click */
            } else {
                int ic = icon_at(mx, my);
                if (ic != -1) {
                    int old = g_sel;
                    if (ic == last_click_icon && ticks - last_click_tick < 50) {
                        last_click_icon = -1;
                        g_sel = ic;
                        action = icon_action[ic];
                    } else {
                        g_sel = ic;
                        last_click_icon = ic;
                        last_click_tick = ticks;
                    }
                    if (old != g_sel) { damage_icon(old); damage_icon(g_sel); }
                }
            }
        } else if (g_dd >= 0 && c == 27) {
            dd_damage(); g_dd = -1;
        } else if (g_menu) {
            if (c == 27 || c == 's' || c == 'S' || c == '\t') { g_menu = false; damage_menu(); }
            else if (c == 1) { menu_move(-1); }
            else if (c == 2) { menu_move(1); }
            else if (c == '\n') { g_menu = false; damage_menu(); action = menu_action[g_msel]; }
        } else if (gwin_count() > 0 && gwin_key((int)c)) {
            /* the window manager marked the window's client area */
        } else if (c == 's' || c == 'S' || c == '\t') {
            g_menu = true; g_msel = 0; damage_menu();
        } else if (c == 'r' || c == 'R') {
            do_power(1); request_full_repaint();
        } else if (c == 1 || c == 2 || c == 3 || c == 4) {
            int old = g_sel;
            if (c == 1) { if (g_sel % 5 > 0) g_sel--; }
            else if (c == 2) { if (g_sel % 5 < 4 && g_sel < ICON_COUNT - 1) g_sel++; }
            else if (c == 3) { if (g_sel >= 5) g_sel -= 5; }
            else { if (g_sel + 5 < ICON_COUNT) g_sel += 5; }
            if (old != g_sel) { damage_icon(old); damage_icon(g_sel); }
        } else if (c == '\n' && !gfx_dark) {
            action = icon_action[g_sel];
        }

        if (action != -1) {
            if (action < 100) refresh();   // close the menu on screen before a text app opens
            do_action(term, action);
            if (action < 100 || action >= 200) request_full_repaint();   // text apps and dialogs paint over the whole screen
        }
        if (gfx_dark) {                                    // keep the dock (open windows) and the top bar (network) up to date
            static unsigned int dsig = 0, tsig = 0; unsigned int ds = 7, ts = (net_up() ? net_ip() | 1u : (net_present() ? 2u : 0u)) ^ (net_killed() ? 0x80000000u : 0u);
            for (int i = 0, n = gwin_count(); i < n; i++) ds = ds * 31 + (unsigned)gwin_app_at(i) * 3 + (gwin_is_front(i) ? 1u : 0u);
            if (ds != dsig) { dsig = ds; gwin_damage_rect(0, BAR_H, DOCK_W, GFX_HT - BAR_H); }
            if (ts != tsig) { tsig = ts; gwin_damage_rect(0, 0, GFX_W, BAR_H); }
        }
        flush_paint(force || action != -1);
    }
}
