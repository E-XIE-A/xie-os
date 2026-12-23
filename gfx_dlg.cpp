// XIE pixel dialogs (Vista / Aero look). See gfx_dlg.h.
#include "gfx.h"
#include "gfx_assets.h"
#include "gfx_vista.h"
#include "gfx_dlg.h"
#include "gfx_fat.h"
#include "gfx_cfg.h"

// ---- things that live in kernel.cpp ----
extern volatile unsigned int ticks;
extern volatile int mouse_x, mouse_y;
extern volatile bool mouse_prev_left;
extern volatile bool mouse_listening;
extern volatile bool mouse_moved;
extern volatile bool mouse_clicked;
extern volatile int key_head, key_tail;
char read_key();
void beep(unsigned int frequency, unsigned int hundredths);
void wait_ticks(unsigned int hundredths);
void reboot_now();
void power_off();
void disk_init();
void disk_load();
void settings_load();

char gdlg_user[16] = "AIE";

// ======================= helpers =======================

// 5x7 pixel patterns for the letters X, I, E (each row is 5 characters)
static const char* const pat_x[7] = {"#...#", ".#.#.", "..#..", "..#..", "..#..", ".#.#.", "#...#"};
static const char* const pat_e[7] = {"#####", "#....", "#....", "####.", "#....", "#....", "#####"};

static bool sp_scan = false;                                                   // true = letters are drawn with scanlines (a 1 pixel gap every 4th row)

static void big_block(int x, int y, int w, int h, unsigned int c) {
    if (!sp_scan) { gfx_fill(x, y, w, h, c); return; }
    for (int yy = 0; yy < h; yy += 4) gfx_fill(x, y + yy, w, (h - yy < 3) ? (h - yy) : 3, c);
}

static void big_letter(const char* const* pat, int x, int y, int s, unsigned int c) {
    for (int r = 0; r < 7; r++)
        for (int k = 0; k < 5; k++)
            if (pat[r][k] == '#') big_block(x + k * s, y + r * s, s, s, c);
}

// draws the word XIE: X and E are 5*s wide, the I is a 1*s bar, gaps 2*s. Total width = 15*s, height 7*s
static void big_xie(int x, int y, int s, unsigned int c) {
    big_letter(pat_x, x, y, s, c);
    big_block(x + 7 * s, y, s, 7 * s, c);                                  // the I is one plain straight bar (no top or bottom serifs)
    big_letter(pat_e, x + 10 * s, y, s, c);
}

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }

static void text_center(int cx, int y, const char* s, unsigned int fg, long bg) {
    gfx_text(cx - gfx_text_width(s) / 2, y, s, fg, bg);
}

// ---- Aero helpers (static, local to this file) ----
static void shadow_rings(int x, int y, int w, int h, int n) {          // soft drop shadow made of stacked translucent rounded rects
    for (int k = n; k >= 1; k--) gfx_blend_gv(x - k, y - k + 4, w + 2 * k, h + 2 * k, 0x000814, 0x000814, 9, 9, 5, 5);
}

static void glow_rings(int x, int y, int w, int h) {                    // blue focus / hover glow around a control
    for (int k = 3; k >= 1; k--) gfx_blend_gv(x - k, y - k, w + 2 * k, h + 2 * k, 0x58A8F0, 0x58A8F0, 70 / k, 70 / k, 5, 5);
}

// glass frame with a pale body, like a Vista dialog; title is drawn with a glow on the glass strip
static void glass_frame(int x, int y, int w, int h, const char* title) {
    shadow_rings(x, y, w, h, 10);
    gfx_blend_gv(x, y, w, h, 0x82B4E8, 0x2C5490, 238, 246, 5, 5);
    gfx_blend(x + 3, y + 1, w - 6, 26, 0xFFFFFF, 40);                   // subtle sheen on the title strip
    gfx_blend(x + 5, y, w - 10, 1, 0xFFFFFF, 170);
    gfx_blend(x + 5, y + h - 1, w - 10, 1, 0x000000, 150);
    gfx_blend(x, y + 5, 1, h - 10, 0x0A1830, 120);
    gfx_blend(x + w - 1, y + 5, 1, h - 10, 0x0A1830, 120);
    gfx_blend(x + 1, y + 5, 1, h - 10, 0xFFFFFF, 60);
    gfx_blend(x + w - 2, y + 5, 1, h - 10, 0xFFFFFF, 60);
    gfx_text_glow(x + 14, y + 6, title, 0xFFFFFF);
    gfx_blend_gv(x + 6, y + 28, w - 12, h - 34, 0xF7FAFE, 0xE2EAF4, 256, 256, 3, 3);   // body
    gfx_blend(x + 6, y + 28, w - 12, 1, 0x0A1830, 90);
}

static void aero_button(int x, int y, int w, int h, const char* label, bool pressed, bool focus) {
    if (focus) glow_rings(x, y, w, h);
    gfx_blend_gv(x, y, w, h, pressed ? 0xC2D3E8 : 0xFBFDFF, pressed ? 0xA6BCD8 : 0xCDDBEC, 256, 256, 4, 4);
    gfx_blend(x + 1, y + h / 2, w - 2, h / 2 - 1, 0x8FA9CC, pressed ? 30 : 38);
    gfx_blend(x + 3, y + 1, w - 6, 1, 0xFFFFFF, pressed ? 80 : 220);
    unsigned int bc = focus ? 0x2F75B0 : 0x6E7F94;
    gfx_blend(x + 3, y, w - 6, 1, bc, 235);
    gfx_blend(x + 3, y + h - 1, w - 6, 1, bc, 235);
    gfx_blend(x, y + 3, 1, h - 6, bc, 235);
    gfx_blend(x + w - 1, y + 3, 1, h - 6, bc, 235);
    int o = pressed ? 1 : 0;
    gfx_text(x + (w - gfx_text_width(label)) / 2 + o, y + (h - 16) / 2 + o, label, 0x14283C, -1);
}

static int isqrt(int v) { int r = 0; while ((r + 1) * (r + 1) <= v) r++; return r; }

// soft elliptical light blob: n stacked shrinking ellipses (used for the aurora)
static void blob(int cx, int cy, int rx, int ry, unsigned int c, int a) {
    const int L = 14;
    for (int l = 0; l < L; l++) {
        int ey = ry * (L - l) / L;
        int ex = rx * (L - l) / L;
        for (int y = -ey; y <= ey; y++) {
            int hw = ex * isqrt(1000000 - (y * 1000 / (ey ? ey : 1)) * (y * 1000 / (ey ? ey : 1))) / 1000;
            if (hw > 0) gfx_blend(cx - hw, cy + y, hw * 2, 1, c, a);
        }
    }
}

static void aurora_bg() {                                               // used where the wallpaper is not ready yet (boot splash)
    gfx_gradient_v(0, 0, gfx_w, gfx_h, 0x15191F, 0x0A0C10);            // Dark Pro: plain dark, no colour
}

static void dim_wallpaper(int a) {                                      // wallpaper + dark veil, for the shutdown screens
    gfx_wallpaper_blit(0, 0, gfx_w, gfx_h);
    gfx_blend(0, 0, gfx_w, gfx_h, 0x000814, a);
}

static bool inside(int px, int py, int x, int y, int w, int h) {
    return px >= x && py >= y && px < x + w && py < y + h;
}

// while the left mouse button is held, keep calling this loop; returns when released
static void sleep_tick() { asm volatile ("hlt"); }

// ======================= shutdown dialog =======================

static unsigned int* const saved_px = (unsigned int*)0x2800000;   // high RAM: the kernel BSS must stay below 0xA0000 (the VGA window overlaps RAM there)

static const char* const choice_name[2] = {"Shut down", "Restart"};
static const char* const choice_desc[2][3] = {
    {"Ends your session and shuts down", "so that you can safely turn off", "the power."},
    {"Ends your session and restarts", "the computer.", ""}
};

#define SD_W 400
#define SD_H 200
#define SD_M 16                                                       // margin saved around the dialog (for the soft shadow)
#define SD_COMBO_X 80
#define SD_COMBO_Y 66
#define SD_COMBO_W 280
#define SD_OK_X 210
#define SD_CANCEL_X 300
#define SD_BTN_Y 160

static void sd_draw(int dx, int dy, int sel, int pressed) {
    glass_frame(dx, dy, SD_W, SD_H, "Shut Down XIE");
    gfx_icon(dx + 22, dy + 44, vicon_computer.pal, vicon_computer.p48, 48, 48);
    gfx_text(dx + 80, dy + 40, "What do you want the computer to do?", 0x14283C, -1);
    // the drop-down box
    int cx = dx + SD_COMBO_X, cy = dy + SD_COMBO_Y;
    gfx_blend_gv(cx, cy, SD_COMBO_W, 24, 0xFFFFFF, 0xE6EEF8, 256, 256, 3, 3);
    gfx_blend(cx + 3, cy, SD_COMBO_W - 6, 1, 0x6E7F94, 235);
    gfx_blend(cx + 3, cy + 23, SD_COMBO_W - 6, 1, 0x9FB0C4, 235);
    gfx_blend(cx, cy + 3, 1, 18, 0x6E7F94, 235);
    gfx_blend(cx + SD_COMBO_W - 1, cy + 3, 1, 18, 0x6E7F94, 235);
    gfx_blend_gv(cx + 3, cy + 3, SD_COMBO_W - 30, 18, 0xDCEEFF, 0xA9D0F5, 256, 256, 2, 2);   // selected row
    gfx_blend(cx + 4, cy + 3, SD_COMBO_W - 32, 1, 0xFFFFFF, 200);
    gfx_text(cx + 9, cy + 4, choice_name[sel], 0x0A1E36, -1);
    // arrow button (right end of the box)
    int ax = cx + SD_COMBO_W - 24;
    if (pressed == 3) glow_rings(cx, cy, SD_COMBO_W, 24);
    gfx_blend_gv(ax, cy + 2, 22, 20, pressed == 3 ? 0xB8CCE4 : 0xF4F8FD, pressed == 3 ? 0x9CB6D6 : 0xC6D6E8, 256, 256, 2, 2);
    gfx_blend(ax, cy + 2, 1, 20, 0x8497AE, 200);
    for (int i = 0; i < 4; i++) gfx_hline(ax + 6 + i, cy + 9 + i, 8 - 2 * i, 0x24405E);
    for (int i = 0; i < 3; i++) {
        if (choice_desc[sel][i][0]) gfx_text(dx + 80, dy + 100 + i * 16, choice_desc[sel][i], 0x3A4A5C, -1);
    }
    // footer
    gfx_blend(dx + 6, dy + 150, SD_W - 12, 1, 0xB4C4D8, 255);
    gfx_blend(dx + 6, dy + 151, SD_W - 12, SD_H - 157, 0xC6D6EA, 150);
    aero_button(dx + SD_OK_X, dy + SD_BTN_Y, 80, 26, "OK", pressed == 1, true);
    aero_button(dx + SD_CANCEL_X, dy + SD_BTN_Y, 80, 26, "Cancel", pressed == 2, false);
}

int gdlg_shutdown(int initial) {
    bool old_listen = mouse_listening;
    mouse_listening = true;
    gfx_noclip();
    int dx = (gfx_w - SD_W) / 2, dy = (gfx_h - SD_H) / 2;
    const int RW = SD_W + 2 * SD_M, RH = SD_H + 2 * SD_M;
    for (int y = 0; y < RH; y++)
        for (int x = 0; x < RW; x++)
            saved_px[y * RW + x] = gfx_getpixel(dx - SD_M + x, dy - SD_M + y);
    int sel = (initial == 1) ? 1 : 0;
    int result = -2;
    gfx_cursor_show(true);
    sd_draw(dx, dy, sel, 0);
    gfx_flip();
    gfx_cursor_set(mouse_x, mouse_y);
    beep(440, 4);
    while (result == -2) {
        char c = read_key();
        if (c == 6) { gfx_cursor_set(mouse_x, mouse_y); continue; }
        if (c == 20) continue;
        bool redraw = false;
        if (c == '\n') { result = sel; beep(660, 5); }
        else if (c == 27) { result = -1; }
        else if (c == 1 || c == 2 || c == 3 || c == 4) { sel = 1 - sel; redraw = true; }
        else if (c == 5) {
            int mx = mouse_x, my = mouse_y;
            int hit = 0;
            if (inside(mx, my, dx + SD_COMBO_X, dy + SD_COMBO_Y, SD_COMBO_W, 24)) hit = 3;
            else if (inside(mx, my, dx + SD_OK_X, dy + SD_BTN_Y, 80, 26)) hit = 1;
            else if (inside(mx, my, dx + SD_CANCEL_X, dy + SD_BTN_Y, 80, 26)) hit = 2;
            if (hit) {
                int pressed = hit;
                sd_draw(dx, dy, sel, pressed); gfx_flip();
                while (mouse_prev_left) {
                    int hx = mouse_x, hy = mouse_y;
                    bool over = (hit == 3) ? inside(hx, hy, dx + SD_COMBO_X, dy + SD_COMBO_Y, SD_COMBO_W, 24)
                              : (hit == 1) ? inside(hx, hy, dx + SD_OK_X, dy + SD_BTN_Y, 80, 26)
                              : inside(hx, hy, dx + SD_CANCEL_X, dy + SD_BTN_Y, 80, 26);
                    int np = over ? hit : 0;
                    if (np != pressed) { pressed = np; sd_draw(dx, dy, sel, pressed); gfx_flip(); }
                    gfx_cursor_set(mouse_x, mouse_y);
                    sleep_tick();
                }
                if (pressed == 3) { sel = 1 - sel; redraw = true; }
                else if (pressed == 1) { result = sel; beep(660, 5); }
                else if (pressed == 2) result = -1;
                else redraw = true;
                mouse_moved = false;
            }
        }
        if (redraw && result == -2) { sd_draw(dx, dy, sel, 0); gfx_flip(); gfx_cursor_set(mouse_x, mouse_y); }
    }
    if (result == -1) {
        for (int y = 0; y < RH; y++)
            for (int x = 0; x < RW; x++)
                gfx_pixel(dx - SD_M + x, dy - SD_M + y, saved_px[y * RW + x]);
        gfx_flip();
        gfx_cursor_set(mouse_x, mouse_y);
    }
    mouse_listening = old_listen;
    return result;
}

// ======================= restart / shutdown screens =======================

#define BP_W 280                                                      // progress track width on the shutdown / restart screens

static void blue_screen(const char* msg) {
    gfx_noclip();
    gfx_cursor_show(false);
    dim_wallpaper(90);
    int cx = gfx_w / 2, cy = gfx_h / 2;
    int pw = 380, ph = 190, px = cx - pw / 2, py = cy - ph / 2;
    shadow_rings(px, py, pw, ph, 12);
    gfx_blend_gv(px, py, pw, ph, 0x7FB0E6, 0x1E4272, 215, 232, 5, 5);
    gfx_blend_gv(px + 3, py + 1, pw - 6, ph / 2, 0xFFFFFF, 0xFFFFFF, 34, 0, 4, 0);
    gfx_blend(px + 5, py, pw - 10, 1, 0xFFFFFF, 180);
    gfx_blend(px + 5, py + ph - 1, pw - 10, 1, 0x000000, 150);
    gfx_blend(px, py + 5, 1, ph - 10, 0xFFFFFF, 70);
    gfx_blend(px + pw - 1, py + 5, 1, ph - 10, 0xFFFFFF, 70);
    gfx_icon(cx - 28, py + 20, vi_orb_pal, vi_orb_px, 56, 56);
    gfx_text_glow(cx - gfx_text_width(msg) / 2, py + 92, msg, 0xFFFFFF);
    int tx = cx - BP_W / 2, ty = py + 130;
    gfx_blend_gv(tx - 1, ty - 1, BP_W + 2, 16, 0xFFFFFF, 0xFFFFFF, 60, 60, 4, 4);   // track
    gfx_blend_gv(tx, ty, BP_W, 14, 0x061428, 0x10294A, 235, 235, 4, 4);
    gfx_flip();
}

static void blue_progress(int ms_steps) {
    int cx = gfx_w / 2, cy = gfx_h / 2;
    int tx = cx - BP_W / 2, ty = cy - 95 + 130;
    for (int i = 0; i < ms_steps; i++) {
        int fw = (i + 1) * (BP_W - 4) / ms_steps;
        gfx_blend_gv(tx + 2, ty + 2, fw, 10, 0x9AD8FF, 0x2C7AD0, 250, 250, 3, 3);
        gfx_blend(tx + 3, ty + 2, fw - 2, 4, 0xFFFFFF, 70);
        gfx_flip_rect(tx - 2, ty - 2, BP_W + 4, 18);
        wait_ticks(120 / ms_steps);
    }
}

void gdlg_restart_screen() {
    blue_screen("Restarting XIE...");
    beep(500, 12);
    blue_progress(15);
    wait_ticks(10);
    reboot_now();
}

void gdlg_shutdown_screen() {
    blue_screen("XIE is shutting down...");
    blue_progress(15);
    gfx_noclip();
    gfx_gradient_v(0, 0, gfx_w, gfx_h, 0x0A1A30, 0x02060E);
    const char* m = "It's now safe to turn off your computer.";
    int cx = gfx_w / 2, cy = gfx_h / 2;
    int pw = 420, ph = 70, px = cx - pw / 2, py = cy - ph / 2;
    shadow_rings(px, py, pw, ph, 8);
    gfx_blend_gv(px, py, pw, ph, 0x4A78B0, 0x1A3458, 150, 170, 5, 5);
    gfx_blend(px + 5, py, pw - 10, 1, 0xFFFFFF, 130);
    gfx_text_glow(cx - gfx_text_width(m) / 2, cy - 8, m, 0xFFE0A8);
    gfx_flip();
    beep(784, 10);
    wait_ticks(12);
    beep(523, 20);
    wait_ticks(30);
    power_off();
}

// ======================= boot splash =======================

static bool splash_wait(unsigned int hundredths) {
    unsigned int start = ticks;
    while (ticks - start < hundredths) {
        if (key_head != key_tail) return true;
        asm volatile ("hlt");
    }
    return false;
}

static const int SP_W = 406;                 // progress track width
static int SP_TX = 309, SP_TY = 330;         // progress track position (set in gdlg_boot_splash so it is centred on any screen size)

static void splash_status(const char* msg) {
    gfx_clip(0, SP_TY + 30, gfx_w, 24);
    aurora_bg();
    gfx_noclip();
    gfx_text(gfx_w / 2 - gfx_text_width(msg) / 2, SP_TY + 36, msg, 0xC8CDD4, -1);
    gfx_flip_rect(0, SP_TY + 30, gfx_w, 24);
}

#define SP_GREEN 0x3DFF8A                                                      // the XIE green

static unsigned int sp_rand_state = 12345;
static unsigned int sp_rand() {                                                // tiny random numbers for the glitch effect
    sp_rand_state = sp_rand_state * 1103515245u + 12345u;
    return (sp_rand_state >> 16) & 0x7FFF;
}


// glitch frame: the word is drawn in thin slices, each slice is shifted sideways by a random amount.
// "amount" 0 = clean word, bigger = more broken. "show" (0..8) = how many slices are drawn at all.
static void splash_glitch(int wx, int wy, int amount, int show) {
    gfx_clip(wx - 90, wy - 40, 15 * 8 + 180, 7 * 8 + 54);
    aurora_bg();
    gfx_noclip();
    sp_scan = true;                                                            // scanline look (a thin gap every 4th pixel row)
    for (int r = 0; r < 14; r++) {
        if ((int)(sp_rand() % 8) >= show) continue;                            // this slice is not on yet
        int off = amount ? (int)(sp_rand() % (2 * amount + 1)) - amount : 0;
        unsigned int col = (amount > 10 && (sp_rand() & 3) == 0) ? 0xE6FFF0 : SP_GREEN;   // sometimes a white flash
        gfx_clip(wx - 90, wy + r * 4, 15 * 8 + 180, 4);
        big_xie(wx + off, wy, 8, col);
        gfx_noclip();
    }
    sp_scan = false;
    gfx_flip_rect(wx - 90, wy - 40, 15 * 8 + 180, 7 * 8 + 54);
}

// the finished word: dim green glow, green letters, scanlines, a bright line that sweeps down it, and a blinking cursor
static void splash_logo(int wx, int wy, int sweep, bool cursor) {
    gfx_clip(wx - 90, wy - 40, 15 * 8 + 180, 7 * 8 + 54);
    aurora_bg();
    gfx_noclip();
    sp_scan = true;
    big_xie(wx + 2, wy + 2, 8, 0x0E4A28);
    big_xie(wx, wy, 8, SP_GREEN);
    sp_scan = false;
    if (sweep >= 0) gfx_blend(wx - 4, wy + sweep, 15 * 8 + 8, 3, 0xBFFFD8, 120);
    if (cursor) gfx_fill(wx + 15 * 8 + 12, wy + 7 * 8 - 8, 24, 8, SP_GREEN);
    gfx_flip_rect(wx - 90, wy - 40, 15 * 8 + 180, 7 * 8 + 54);
}

void gdlg_boot_splash() {
    gfx_noclip();
    gfx_cursor_show(false);
    aurora_bg();
    bool skip = false;
    int oy = (gfx_h > 768) ? (gfx_h - 768) / 2 : 0;                           // everything sits in the middle of the screen, also when it is taller than 768
    int wx = (gfx_w - 15 * 8) / 2, wy = 212 + oy;
    SP_TX = (gfx_w - SP_W) / 2;                                                // the bar is centred left to right
    SP_TY = 330 + oy;
    gfx_flip();
    for (int f = 0; f < 9; f++) {                                              // digital start-up: the word flickers on, slice by slice, and settles
        splash_glitch(wx, wy, (8 - f) * 3, f + 1);
        if (!skip) skip = splash_wait(6);
    }
    splash_logo(wx, wy, -1, false);
    if (!skip) skip = splash_wait(20);
    gfx_blend(wx, wy + 7 * 8 + 14, 15 * 8, 2, SP_GREEN, 150);
    const char* tagline = "Built from scratch in C++ and assembly";
    gfx_text(gfx_w / 2 - gfx_text_width(tagline) / 2, 298 + oy, tagline, 0x8E959E, -1);
    const char* foot = "XIE - a hobby operating system";
    gfx_text(gfx_w / 2 - gfx_text_width(foot) / 2, gfx_h - 40, foot, 0x6C737C, -1);
    gfx_blend_gv(SP_TX - 1, SP_TY - 1, 408, 18, SP_GREEN, SP_GREEN, 60, 60, 5, 5);   // track
    gfx_blend_gv(SP_TX, SP_TY, 406, 16, 0x0B0D11, 0x1A1E24, 235, 235, 5, 5);
    gfx_flip();

    for (int i = 0; i < 40; i++) {
        if (i == 0) { splash_status("Checking for a data disk..."); disk_init(); }
        else if (i == 14) { splash_status("Loading your files..."); disk_load(); settings_load(); fat_mount(); cfg_init(); }
        else if (i == 30) splash_status("Starting the desktop...");
        int fw = (i + 1) * 402 / 40;
        gfx_blend_gv(SP_TX + 2, SP_TY + 2, fw, 12, 0x5CFFA0, 0x1FA85A, 250, 250, 4, 4);
        gfx_blend(SP_TX + 3, SP_TY + 2, fw - 2, 5, 0xFFFFFF, 70);
        gfx_flip_rect(SP_TX, SP_TY, 406, 16);
        splash_logo(wx, wy, (i * 5) % 56, ((i / 3) & 1) == 0);                 // the bright line sweeps down the word, the cursor blinks
        if (!skip) skip = splash_wait(4);
    }
    if (!skip) {
        splash_status("Welcome to XIE!");
        skip = splash_wait(12);
        if (!skip) { skip = splash_wait(12); }
        if (!skip) { splash_wait(40); }
    }
    asm volatile ("cli");
    key_tail = key_head;
    asm volatile ("sti");
}

// (the log-on screen with profiles lives in gfx_logon.cpp)
