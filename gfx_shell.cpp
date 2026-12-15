// gfx_shell.cpp : the pixel desktop: wallpaper, icons, taskbar, Start menu and the main event loop.
#include "gfx.h"
#include "gfx_task.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_shell.h"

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
#define TB_Y      572
#define TB_H      28
#define ICON_COUNT 9
#define CELL_W    90
#define CELL_H    75
#define CELL_HIT  58

// Action codes: 0..5 = text app number, 100+GA_* = pixel window, 200 restart, 201 shut down
#define ACT_RESTART  200
#define ACT_SHUTDOWN 201

static const char* const icon_label[ICON_COUNT] = {
    "My Computer", "Notes", "Files", "Calculator", "Terminal", "Snake", "Settings", "Paint", "Minesweeper"
};
static const int icon_action[ICON_COUNT] = {
    100 + GA_SYSINFO, 100 + GA_NOTES, 100 + GA_FILES, 100 + GA_CALC, 100 + GA_TERMINAL, 100 + GA_SNAKE, 100 + GA_SETTINGS, 100 + GA_PAINT, 100 + GA_MINES
};
static const unsigned char* icon_sprite(int i) {
    switch (i) {
    case 0: return icon32_computer;
    case 1: return icon32_notes;
    case 2: return icon32_files;
    case 3: return icon32_calc;
    case 4: return icon32_terminal;
    case 5: return icon32_snake;
    case 6: return icon32_settings;
    case 7: return icon32_paint;
    default: return icon32_mines;
    }
}
static int icon_x(int i) { return 4 + (i / 5) * CELL_W; }
static int icon_y(int i) { return 8 + (i % 5) * CELL_H; }

// ---- start menu table ----
#define MENU_N 13
static const char* const menu_label[MENU_N] = {
    "Notes", "Files", "Calculator", "Terminal", "Snake", "Paint", "Minesweeper", 0,
    "Settings", "System Info", 0, "Restart...", "Shut Down..."
};
static const int menu_action[MENU_N] = {
    100 + GA_NOTES, 100 + GA_FILES, 100 + GA_CALC, 100 + GA_TERMINAL, 100 + GA_SNAKE, 100 + GA_PAINT, 100 + GA_MINES, -1,
    100 + GA_SETTINGS, 100 + GA_SYSINFO, -1, ACT_RESTART, ACT_SHUTDOWN
};
static const unsigned char* menu_icon(int i) {
    switch (i) {
    case 0: return icon16_notes;
    case 1: return icon16_files;
    case 2: return icon16_calc;
    case 3: return icon16_terminal;
    case 4: return icon16_snake;
    case 5: return icon16_paint;
    case 6: return icon16_mines;
    case 8: return icon16_settings;
    case 9: return icon16_sysinfo;
    case 11: return icon16_restart;
    default: return icon16_shutdown;
    }
}
#define MX 2
#define MW 190
#define MENU_ITEM_H 24
#define MENU_SEP_H  8
#define BANNER_W 24

static int menu_height() {
    int h = 4;
    for (int i = 0; i < MENU_N; i++) h += menu_label[i] ? MENU_ITEM_H : MENU_SEP_H;
    return h;
}
static int menu_top() { return TB_Y - menu_height(); }
// y of entry i
static int menu_entry_y(int i) {
    int y = menu_top() + 2;
    for (int k = 0; k < i; k++) y += menu_label[k] ? MENU_ITEM_H : MENU_SEP_H;
    return y;
}
// entry under point, or -1 (separators and outside give -1)
static int menu_hit(int x, int y) {
    if (x < MX + 2 || x >= MX + MW - 2) return -1;
    for (int i = 0; i < MENU_N; i++) {
        int ey = menu_entry_y(i);
        int eh = menu_label[i] ? MENU_ITEM_H : MENU_SEP_H;
        if (y >= ey && y < ey + eh) return menu_label[i] ? i : -1;
    }
    return -1;
}
static bool in_menu(int x, int y) {
    return x >= MX && x < MX + MW && y >= menu_top() && y < TB_Y;
}

// ---- state ----
static int g_sel = 0;              // selected desktop icon
static bool g_menu = false;
static int g_msel = 0;             // highlighted menu entry
static int g_clock_h = 12, g_clock_m = 0;
static bool g_clock_pm = false;

// ---- CMOS clock ----
static unsigned char cmos_read(unsigned char reg) {
    sh_outb(0x70, reg);
    return sh_inb(0x71);
}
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
    gfx_fill(0, 0, 800, TB_Y, C_DESKTOP);
    for (int i = 0; i < ICON_COUNT; i++) {
        int cx = icon_x(i), cy = icon_y(i);
        if (!rects_hit(cx, cy, CELL_W, CELL_H, rx, ry, rw, rh)) continue;
        gfx_sprite(cx + (CELL_W - 32) / 2, cy + 2, icon_sprite(i), 32, 32);
        const char* lb = icon_label[i];
        int w = gfx_text_width(lb);
        int lx = cx + (CELL_W - w) / 2, ly = cy + 38;
        if (i == g_sel) {
            gfx_fill(lx - 2, ly - 1, w + 4, 18, C_SELECT);
            draw_dotted(lx - 2, ly - 1, w + 4, 18);
            gfx_text(lx, ly, lb, C_WHITE, -1);
        } else {
            gfx_text(lx + 1, ly + 1, lb, 0x000000, -1);
            gfx_text(lx, ly, lb, C_WHITE, -1);
        }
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
    case GA_TERMINAL: return gapp_terminal.title;
    case GA_SNAKE: return gapp_snake.title;
    case GA_SETTINGS: return gapp_settings.title;
    default: return gapp_mines.title;
    }
}
static const unsigned char* app_icon(int a) {
    const unsigned char* p = 0;
    switch (a) {
    case GA_CALC: p = gapp_calc.icon16; if (!p) p = icon16_calc; break;
    case GA_SYSINFO: p = gapp_sysinfo.icon16; if (!p) p = icon16_sysinfo; break;
    case GA_PAINT: p = gapp_paint.icon16; if (!p) p = icon16_paint; break;
    case GA_NOTES: p = icon16_notes; break;
    case GA_FILES: p = icon16_files; break;
    case GA_TERMINAL: p = icon16_terminal; break;
    case GA_SNAKE: p = icon16_snake; break;
    case GA_SETTINGS: p = icon16_settings; break;
    default: p = gapp_mines.icon16; if (!p) p = icon16_mines; break;
    }
    return p;
}
#define START_X 2
#define START_W 74
#define QL_X 86
#define WB_X 152
#define TRAY_X 702
#define TRAY_W 96

static void tb_sep(int x) {
    gfx_vline(x, TB_Y + 4, 20, C_SHADOW);
    gfx_vline(x + 1, TB_Y + 4, 20, C_HILITE);
}
// geometry of window button i (n buttons total)
static void wbtn_geom(int i, int n, int* bx, int* bw) {
    int avail = TRAY_X - 4 - WB_X;
    int w = avail / (n > 0 ? n : 1) - 2;
    if (w > 160) w = 160;
    *bw = w;
    *bx = WB_X + i * (w + 2);
}
static void draw_taskbar() {
    gfx_fill(0, TB_Y, 800, TB_H, C_FACE);
    gfx_hline(0, TB_Y, 800, C_HILITE);
    // Start button
    int off = g_menu ? 1 : 0;
    gfx_bevel(START_X, TB_Y + 2, START_W, 24, g_menu ? GFX_SUNKEN : GFX_RAISED);
    gfx_sprite(START_X + 6 + off, TB_Y + 6 + off, logo_dino, 20, 16);
    gfx_text_bold(START_X + 30 + off, TB_Y + 6 + off, "Start", C_TEXT, -1);
    tb_sep(QL_X - 6);
    gfx_sprite(QL_X, TB_Y + 6, icon16_notes, 16, 16);
    gfx_sprite(QL_X + 20, TB_Y + 6, icon16_files, 16, 16);
    gfx_sprite(QL_X + 40, TB_Y + 6, icon16_terminal, 16, 16);
    tb_sep(QL_X + 60);
    // window buttons
    int n = gwin_count();
    for (int i = 0; i < n; i++) {
        int bx, bw;
        wbtn_geom(i, n, &bx, &bw);
        int a = gwin_app_at(i);
        bool front = gwin_is_front(i);
        gfx_bevel(bx, TB_Y + 2, bw, 24, front ? GFX_SUNKEN : GFX_RAISED);
        int o = front ? 1 : 0;
        gfx_sprite(bx + 4 + o, TB_Y + 6 + o, app_icon(a), 16, 16);
        char buf[24];
        const char* t = app_title(a);
        int maxc = (bw - 28) / 8;
        if (maxc > 22) maxc = 22;
        int k = 0;
        while (t[k] && k < maxc) { buf[k] = t[k]; k++; }
        buf[k] = 0;
        if (front) gfx_text_bold(bx + 24 + o, TB_Y + 6 + o, buf, C_TEXT, -1);
        else gfx_text(bx + 24, TB_Y + 6, buf, C_TEXT, -1);
    }
    // tray
    gfx_bevel(TRAY_X, TB_Y + 2, TRAY_W, 24, GFX_SUNKEN);
    int sx = TRAY_X + 8, sy = TB_Y + 8;           // little speaker
    gfx_fill(sx, sy + 3, 3, 6, C_TEXT);
    gfx_vline(sx + 3, sy + 2, 8, C_TEXT);
    gfx_vline(sx + 4, sy + 1, 10, C_TEXT);
    gfx_vline(sx + 5, sy, 12, C_TEXT);
    gfx_pixel(sx + 8, sy + 4, C_SHADOW); gfx_pixel(sx + 9, sy + 6, C_SHADOW); gfx_pixel(sx + 8, sy + 8, C_SHADOW);
    char cb[9];
    clock_string(cb);
    gfx_text(TRAY_X + TRAY_W - 8 - gfx_text_width(cb), TB_Y + 6, cb, C_TEXT, -1);
}

// ---- start menu ----
static void draw_menu() {
    int top = menu_top(), h = menu_height();
    gfx_fill(MX, top, MW, h, C_FACE);
    gfx_bevel(MX, top, MW, h, GFX_RAISED);
    gfx_gradient_v(MX + 2, top + 2, BANNER_W, h - 4, 0x6C94D8, 0x0A246A);
    int n = str_len(os_name);
    for (int k = 0; k < n; k++) {
        char s[2]; s[0] = os_name[k]; s[1] = 0;
        int y = top + h - 8 - (n - k) * 16;
        gfx_text_bold(MX + 2 + 7, y, s, C_WHITE, -1);
    }
    for (int i = 0; i < MENU_N; i++) {
        int ey = menu_entry_y(i);
        int ex = MX + 2 + BANNER_W;
        int ew = MW - 4 - BANNER_W;
        if (!menu_label[i]) {
            gfx_hline(ex + 2, ey + 3, ew - 4, C_SHADOW);
            gfx_hline(ex + 2, ey + 4, ew - 4, C_HILITE);
            continue;
        }
        bool hot = (i == g_msel);
        if (hot) gfx_fill(ex, ey, ew, MENU_ITEM_H, C_SELECT);
        gfx_sprite(ex + 6, ey + 4, menu_icon(i), 16, 16);
        gfx_text(ex + 30, ey + 4, menu_label[i], hot ? C_WHITE : C_TEXT, -1);
    }
}

// Repaint ONLY the screen rectangle (x,y,w,h): everything is drawn back-to-front (wallpaper, icons, windows,
// taskbar, Start menu) but the base clip makes every drawing call ignore pixels outside the rectangle.
// Then only that rectangle is copied to the screen.
static void paint_region(int x, int y, int w, int h) {
    gfx_set_base_clip(x, y, w, h);
    draw_desktop();
    gwin_draw_all();
    if (rects_hit(0, TB_Y, 800, TB_H, x, y, w, h)) draw_taskbar();
    if (g_menu && rects_hit(MX, menu_top(), MW, menu_height(), x, y, w, h)) draw_menu();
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
        area = 800L * 600L; n = 1; rx[0] = 0; ry[0] = 0; rw[0] = 800; rh[0] = 600;
    }
    if (area * 10 > 800L * 600L * 6) {              // more than 60% of the screen: one full repaint is cheaper
        n = 1; rx[0] = 0; ry[0] = 0; rw[0] = 800; rh[0] = 600;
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
static void damage_icon(int i) { gwin_damage_rect(icon_x(i) - 4, icon_y(i), CELL_W + 8, CELL_H); }
static void damage_menu() {      // the menu rectangle and the Start button (opening/closing the menu changes both)
    gwin_damage_rect(MX, menu_top(), MW, menu_height());
    gwin_damage_rect(0, TB_Y, 82, TB_H);
}
// Repaint just the menu entries a and b (highlight moved). The menu is opaque, so drawing it clipped to one entry is enough.
static void menu_refresh_entry(int i) {
    if (i < 0 || i >= MENU_N) return;
    int ey = menu_entry_y(i);
    int eh = menu_label[i] ? MENU_ITEM_H : MENU_SEP_H;
    gfx_set_base_clip(MX + 2 + BANNER_W, ey, MW - 4 - BANNER_W, eh);
    draw_menu();
    gfx_reset_base_clip();
    gfx_flip_rect(MX + 2 + BANNER_W, ey, MW - 4 - BANNER_W, eh);
}
static void menu_select(int it) {
    if (it == g_msel) return;
    int old = g_msel;
    g_msel = it;
    menu_refresh_entry(old);
    menu_refresh_entry(it);
    gfx_cursor_set(mouse_x, mouse_y);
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

// ---- main loop ----
// How it works now: every event handler only MARKS what changed (gwin_damage_rect / damage_icon / damage_menu ...).
// flush_paint() then repaints just those rectangles. While a window is being dragged, repaints happen at most
// every 2 ticks (20 ms); mouse moves that arrive in between are merged: the kernel only keeps ONE "mouse moved" flag
// and the latest mouse_x/mouse_y, so a slow repaint never builds up a backlog of old positions.
void gfx_shell_main(Terminal& term) {
    unsigned int last_click_tick = 0;
    unsigned int last_sec = 0;          // which second (ticks / 100) we last did the once-a-second work in
    int last_click_icon = -1;
    gfx_cursor_show(true);
    update_clock();
    gwin_damage_all();
    flush_paint(true);
    while (true) {
        mouse_listening = true;
        wake_on_second = true;
        // normally wake once a second (or faster when a text app needs it); if a repaint is waiting for its 2-tick
        // delay, wake after one tick to do it
        wake_every_ticks = gwin_has_damage() ? 1 : (textwin_fast() ? 5 : 100);
        char c = read_key();
        wake_on_second = false;
        mouse_listening = false;
        int mx = mouse_x, my = mouse_y;
        int action = -1;
        bool force = true;              // false for mouse moves and timer wake-ups: those may be rate limited

        if (c == 7) {
            force = false;
            textwin_pump_all();
            if (ticks / 100 != last_sec) {
                last_sec = ticks / 100;
                int oh = g_clock_h, om = g_clock_m; bool op = g_clock_pm;
                update_clock();
                if (oh != g_clock_h || om != g_clock_m || op != g_clock_pm)
                    gwin_damage_rect(TRAY_X, TB_Y, TRAY_W + 2, TB_H);     // only the clock changed: repaint the tray
                gwin_tick();                                             // marks the windows that want a repaint
            }
            if (textwin_take_dirty()) gwin_damage_text_windows();
        } else if (c == 6) {
            force = false;
            gfx_cursor_set(mx, my);
            if (g_menu) {
                int it = menu_hit(mx, my);
                if (it != -1 && it != g_msel) menu_select(it);
            } else if (gwin_count() > 0) {
                gwin_move(mx, my, mouse_prev_left);
            }
        } else if (c == 20) {
            gwin_release(mx, my);
        } else if (c == 5) {
            if (g_menu) {
                int it = menu_hit(mx, my);
                damage_menu();
                if (it != -1) { g_menu = false; action = menu_action[it]; }
                else if (in_menu(mx, my)) { /* banner or separator: stay open */ }
                else { g_menu = false; }
            } else if (my >= TB_Y) {
                if (mx >= START_X && mx < START_X + START_W) {
                    g_menu = true; g_msel = 0;
                    damage_menu();
                } else if (mx >= QL_X && mx < QL_X + 56) {
                    int q = (mx - QL_X) / 20;
                    if (q == 0) action = 100 + GA_NOTES;
                    else if (q == 1) action = 100 + GA_FILES;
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
        } else if (c == '\n') {
            action = icon_action[g_sel];
        }

        if (action != -1) {
            if (action < 100) refresh();   // close the menu on screen before a text app opens
            do_action(term, action);
            if (action < 100 || action >= 200) request_full_repaint();   // text apps and dialogs paint over the whole screen
        }
        flush_paint(force || action != -1);
    }
}
