// XIE pixel dialogs (Windows 2000 look). See gfx_dlg.h.
#include "gfx.h"
#include "gfx_assets.h"
#include "gfx_dlg.h"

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
static const char* const pat_i[7] = {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####"};
static const char* const pat_e[7] = {"#####", "#....", "#....", "####.", "#....", "#....", "#####"};

static void big_letter(const char* const* pat, int x, int y, int s, unsigned int c) {
    for (int r = 0; r < 7; r++)
        for (int k = 0; k < 5; k++)
            if (pat[r][k] == '#') gfx_fill(x + k * s, y + r * s, s, s, c);
}

// draws the word XIE, each letter is 5*s wide, gap 2*s. Total width = 19*s, height 7*s
static void big_xie(int x, int y, int s, unsigned int c) {
    big_letter(pat_x, x, y, s, c);
    big_letter(pat_i, x + 7 * s, y, s, c);
    big_letter(pat_e, x + 14 * s, y, s, c);
}

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }

static void text_center(int cx, int y, const char* s, unsigned int fg, long bg) {
    gfx_text(cx - gfx_text_width(s) / 2, y, s, fg, bg);
}

static void dotted_rect(int x, int y, int w, int h) {
    for (int i = 0; i < w; i += 2) { gfx_pixel(x + i, y, 0); gfx_pixel(x + i, y + h - 1, 0); }
    for (int i = 0; i < h; i += 2) { gfx_pixel(x, y + i, 0); gfx_pixel(x + w - 1, y + i, 0); }
}

static void draw_button(int x, int y, int w, int h, const char* label, bool pressed, bool focus) {
    gfx_fill(x, y, w, h, C_FACE);
    int off = 0;
    if (pressed) {
        gfx_rect(x, y, w, h, C_DKSHADOW);
        gfx_rect(x + 1, y + 1, w - 2, h - 2, C_SHADOW);
        off = 1;
    } else {
        gfx_bevel(x, y, w, h, GFX_BUTTON);
    }
    gfx_text(x + (w - gfx_text_width(label)) / 2 + off, y + (h - 16) / 2 + off, label, C_TEXT, -1);
    if (focus) dotted_rect(x + 4 + off, y + 4 + off, w - 8, h - 8);
}

static void draw_window(int x, int y, int w, int h, const char* title) {
    gfx_fill(x + 4, y + 4, w, h, 0x202020);       // hard drop shadow
    gfx_fill(x, y, w, h, C_FACE);
    gfx_bevel(x, y, w, h, GFX_RAISED);
    gfx_gradient_h(x + 3, y + 3, w - 6, 18, C_TITLE_A, C_TITLE_B);
    gfx_text_bold(x + 8, y + 4, title, C_WHITE, -1);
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

static void sd_draw(int dx, int dy, int sel, int pressed) {
    draw_window(dx, dy, 344, 180, "Shut Down XIE");
    gfx_sprite(dx + 10, dy + 36, icon32_computer, 32, 32);
    gfx_text(dx + 52, dy + 32, "What do you want the computer to do?", C_TEXT, -1);
    // the drop-down look box
    gfx_fill(dx + 52, dy + 54, 256, 22, C_WHITE);
    gfx_bevel(dx + 52, dy + 54, 256, 22, GFX_SUNKEN);
    gfx_fill(dx + 56, dy + 57, 230, 16, C_SELECT);
    gfx_text(dx + 58, dy + 57, choice_name[sel], C_WHITE, -1);
    // arrow button
    gfx_fill(dx + 308 - 20, dy + 56, 18, 18, C_FACE);
    if (pressed == 3) { gfx_rect(dx + 288, dy + 56, 18, 18, C_SHADOW); }
    else gfx_bevel(dx + 288, dy + 56, 18, 18, GFX_RAISED);
    for (int i = 0; i < 4; i++) gfx_hline(dx + 293 + i, dy + 63 + i, 8 - 2 * i, 0);
    for (int i = 0; i < 3; i++) {
        if (choice_desc[sel][i][0]) gfx_text(dx + 52, dy + 86 + i * 16, choice_desc[sel][i], C_TEXT, -1);
    }
    draw_button(dx + 174, dy + 145, 75, 23, "OK", pressed == 1, true);
    draw_button(dx + 259, dy + 145, 75, 23, "Cancel", pressed == 2, false);
}

int gdlg_shutdown(int initial) {
    bool old_listen = mouse_listening;
    mouse_listening = true;
    gfx_noclip();
    int dx = (gfx_w - 344) / 2, dy = (gfx_h - 180) / 2;
    for (int y = 0; y < 192; y++)
        for (int x = 0; x < 352; x++)
            saved_px[y * 352 + x] = gfx_getpixel(dx + x, dy + y);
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
            if (inside(mx, my, dx + 52, dy + 54, 256, 22)) hit = 3;
            else if (inside(mx, my, dx + 174, dy + 145, 75, 23)) hit = 1;
            else if (inside(mx, my, dx + 259, dy + 145, 75, 23)) hit = 2;
            if (hit) {
                int pressed = hit;
                sd_draw(dx, dy, sel, pressed); gfx_flip();
                while (mouse_prev_left) {
                    int hx = mouse_x, hy = mouse_y;
                    bool over = (hit == 3) ? inside(hx, hy, dx + 52, dy + 54, 256, 22)
                              : (hit == 1) ? inside(hx, hy, dx + 174, dy + 145, 75, 23)
                              : inside(hx, hy, dx + 259, dy + 145, 75, 23);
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
        for (int y = 0; y < 192; y++)
            for (int x = 0; x < 352; x++)
                gfx_pixel(dx + x, dy + y, saved_px[y * 352 + x]);
        gfx_flip();
        gfx_cursor_set(mouse_x, mouse_y);
    }
    mouse_listening = old_listen;
    return result;
}

// ======================= restart / shutdown screens =======================

static void blue_screen(const char* msg) {
    gfx_noclip();
    gfx_cursor_show(false);
    gfx_gradient_v(0, 0, gfx_w, gfx_h, C_DESKTOP, 0x1A3A6A);
    int cx = gfx_w / 2, cy = gfx_h / 2;
    big_xie(cx - 28, cy - 100, 3, C_WHITE);
    text_center(cx, cy - 40, msg, C_WHITE, -1);
    gfx_fill(cx - 100, cy, 200, 16, 0x102040);
    gfx_bevel(cx - 100, cy, 200, 16, GFX_SUNKEN);
    gfx_flip();
}

static void blue_progress(int ms_steps) {
    int cx = gfx_w / 2, cy = gfx_h / 2;
    for (int i = 0; i < ms_steps; i++) {
        gfx_fill(cx - 97 + i * 12, cy + 3, 10, 10, gfx_mix(0x0A246A, 0x6FA8E0, i * 256 / 16));
        gfx_flip_rect(cx - 100, cy, 200, 16);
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
    gfx_fill(0, 0, gfx_w, gfx_h, 0);
    text_center(gfx_w / 2, gfx_h / 2 - 8, "It's now safe to turn off your computer.", 0xFF8000, -1);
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

static const int SP_TX = 197, SP_TY = 330;   // progress track position (406x16)

static void splash_status(const char* msg) {
    gfx_fill(0, 360, gfx_w, 24, 0x000018);
    text_center(gfx_w / 2, 366, msg, 0xC0C0C0, -1);
    gfx_flip_rect(0, 360, gfx_w, 24);
}

void gdlg_boot_splash() {
    gfx_noclip();
    gfx_cursor_show(false);
    gfx_fill(0, 0, gfx_w, gfx_h, 0x000018);
    bool skip = false;
    int wx = (gfx_w - 19 * 8) / 2, wy = 150;
    // wordmark fades in: gray, light, white, with blue shadow
    unsigned int fade[4] = {0x404040, 0x808080, 0xFFFFFF, 0xFFFFFF};
    gfx_flip();
    for (int i = 0; i < 4; i++) {
        gfx_fill(wx - 10, wy - 10, 19 * 8 + 30, 7 * 8 + 30, 0x000018);
        if (i >= 2) big_xie(wx + 4, wy + 4, 8, 0x0A246A);
        big_xie(wx, wy, 8, fade[i]);
        gfx_flip_rect(wx - 10, wy - 10, 19 * 8 + 30, 7 * 8 + 30);
        if (!skip) skip = splash_wait(25);
    }
    gfx_fill(wx, wy + 7 * 8 + 14, 19 * 8, 2, 0x3A6EA5);
    const char* tagline = "Built from scratch in C++ and assembly";
    text_center(gfx_w / 2, 250, tagline, 0x808080, -1);
    text_center(gfx_w / 2, gfx_h - 40, "XIE - a hobby operating system", 0x606060, -1);
    gfx_fill(SP_TX, SP_TY, 406, 16, 0x101830);
    gfx_bevel(SP_TX, SP_TY, 406, 16, GFX_SUNKEN);
    gfx_flip();

    for (int i = 0; i < 40; i++) {
        if (i == 0) { splash_status("Checking for a data disk..."); disk_init(); }
        else if (i == 14) { splash_status("Loading your files..."); disk_load(); settings_load(); }
        else if (i == 30) splash_status("Starting the desktop...");
        gfx_fill(SP_TX + 3 + i * 10, SP_TY + 3, 8, 10, gfx_mix(0x0A246A, 0x3A6EA5, i * 256 / 39));
        gfx_flip_rect(SP_TX, SP_TY, 406, 16);
        if (!skip) skip = splash_wait(4);
    }
    if (!skip) {
        splash_status("Welcome to XIE!");
        beep(523, 10);
        skip = splash_wait(12);
        if (!skip) { beep(659, 10); skip = splash_wait(12); }
        if (!skip) { beep(784, 25); splash_wait(40); }
    }
    asm volatile ("cli");
    key_tail = key_head;
    asm volatile ("sti");
}

// (the log-on screen with profiles lives in gfx_logon.cpp)
