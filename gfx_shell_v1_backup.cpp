// gfx_shell.cpp : the pixel desktop: wallpaper, icons, taskbar, Start menu and the main event loop.
#include "gfx.h"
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
    100 + GA_SYSINFO, 0, 1, 100 + GA_CALC, 3, 4, 5, 100 + GA_PAINT, 100 + GA_MINES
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
    0, 1, 100 + GA_CALC, 3, 4, 100 + GA_PAINT, 100 + GA_MINES, -1,
    5, 100 + GA_SYSINFO, -1, ACT_RESTART, ACT_SHUTDOWN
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

static void draw_desktop() {
    gfx_fill(0, 0, 800, TB_Y, C_DESKTOP);
    for (int i = 0; i < ICON_COUNT; i++) {
        int cx = icon_x(i), cy = icon_y(i);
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
    default: return gapp_mines.title;
    }
}
static const unsigned char* app_icon(int a) {
    const unsigned char* p = 0;
    switch (a) {
    case GA_CALC: p = gapp_calc.icon16; if (!p) p = icon16_calc; break;
    case GA_SYSINFO: p = gapp_sysinfo.icon16; if (!p) p = icon16_sysinfo; break;
    case GA_PAINT: p = gapp_paint.icon16; if (!p) p = icon16_paint; break;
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

static void paint_all() {
    draw_desktop();
    gwin_draw_all();
    draw_taskbar();
    if (g_menu) draw_menu();
}
static void refresh() {
    paint_all();
    gfx_flip();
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
    g_msel = i;
}

// ---- main loop ----
void gfx_shell_main(Terminal& term) {
    unsigned int last_click_tick = 0;
    int last_click_icon = -1;
    gfx_cursor_show(true);
    update_clock();
    while (true) {
        refresh();
        bool redraw = false;
        while (!redraw) {
            mouse_listening = true;
            wake_on_second = true;
            char c = read_key();
            wake_on_second = false;
            mouse_listening = false;
            int mx = mouse_x, my = mouse_y;
            int action = -1;

            if (c == 7) {
                update_clock();
                gwin_tick();
                redraw = true;
            } else if (c == 6) {
                gfx_cursor_set(mx, my);
                if (g_menu) {
                    int it = menu_hit(mx, my);
                    if (it != -1 && it != g_msel) {
                        g_msel = it;
                        draw_menu();
                        gfx_flip_rect(MX, menu_top(), MW, menu_height());
                        gfx_cursor_set(mx, my);
                    }
                } else if (gwin_count() > 0) {
                    if (gwin_move(mx, my, mouse_prev_left)) redraw = true;
                }
            } else if (c == 20) {
                if (gwin_release(mx, my)) redraw = true;
            } else if (c == 5) {
                redraw = true;
                if (g_menu) {
                    int it = menu_hit(mx, my);
                    bool on_start = (my >= TB_Y && mx >= START_X && mx < START_X + START_W);
                    if (it != -1) { g_menu = false; action = menu_action[it]; }
                    else if (in_menu(mx, my)) { /* banner or separator: stay open */ }
                    else { g_menu = false; (void)on_start; }
                } else if (my >= TB_Y) {
                    if (mx >= START_X && mx < START_X + START_W) {
                        g_menu = true; g_msel = 0;
                    } else if (mx >= QL_X && mx < QL_X + 56) {
                        int q = (mx - QL_X) / 20;
                        if (q == 0) action = 0;
                        else if (q == 1) action = 1;
                        else if (q == 2) action = 3;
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
                        if (ic == last_click_icon && ticks - last_click_tick < 50) {
                            last_click_icon = -1;
                            g_sel = ic;
                            action = icon_action[ic];
                        } else {
                            g_sel = ic;
                            last_click_icon = ic;
                            last_click_tick = ticks;
                        }
                    }
                }
            } else if (g_menu) {
                redraw = true;
                if (c == 27 || c == 's' || c == 'S' || c == '\t') g_menu = false;
                else if (c == 1) menu_move(-1);
                else if (c == 2) menu_move(1);
                else if (c == '\n') { g_menu = false; action = menu_action[g_msel]; }
            } else if (gwin_count() > 0 && gwin_key((int)c)) {
                redraw = true;
            } else if (c == 's' || c == 'S' || c == '\t') {
                g_menu = true; g_msel = 0; redraw = true;
            } else if (c == 'r' || c == 'R') {
                do_power(1); redraw = true;
            } else if (c == 1) {
                if (g_sel % 5 > 0) g_sel--;
                redraw = true;
            } else if (c == 2) {
                if (g_sel % 5 < 4 && g_sel < ICON_COUNT - 1) g_sel++;
                redraw = true;
            } else if (c == 3) {
                if (g_sel >= 5) g_sel -= 5;
                redraw = true;
            } else if (c == 4) {
                if (g_sel + 5 < ICON_COUNT) g_sel += 5;
                redraw = true;
            } else if (c == '\n') {
                action = icon_action[g_sel];
                redraw = true;
            }

            if (action != -1) {
                if (action < 100) refresh();   // close the menu on screen before a text app opens
                do_action(term, action);
                redraw = true;
            }
        }
    }
}
