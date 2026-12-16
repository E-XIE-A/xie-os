// gfx_logon.cpp : the Vista-style log-on screen with several profiles.
//   * Profiles are saved in the LAST sector of disk.img (sector 2047), so they survive a restart.
//   * Each profile has a name, a colour, and an optional password (stored as a hash, not as plain text).
//   * Click a profile (or use the arrow keys) and press Enter to log on. The "+" tile adds a new profile.
#include "gfx.h"
#include "gfx_assets.h"
#include "gfx_dlg.h"
#include "gfx_vista.h"

// ---- things that live in kernel.cpp ----
extern volatile unsigned int ticks;
extern volatile int mouse_x, mouse_y;
extern volatile bool mouse_prev_left;
extern volatile bool mouse_listening;
extern volatile bool mouse_moved;
extern bool disk_present;
char read_key();
void beep(unsigned int frequency, unsigned int hundredths);
bool disk_read_sector(unsigned int lba, unsigned short* buffer);
bool disk_write_sector(unsigned int lba, unsigned short* buffer);

#define PROFILE_SECTOR 2047
#define MAX_PROFILES   6
#define PROFILE_MAGIC  0x46525058      // "XPRF"

// One 512-byte sector: how the profile list is stored on the disk.
struct ProfileRecord {
    unsigned int magic;
    unsigned int count;
    unsigned int last;                       // profile used most recently (selected first next time)
    unsigned int pwhash[MAX_PROFILES];       // 0 = no password
    unsigned int color[MAX_PROFILES];        // index into avatar_color[]
    char name[MAX_PROFILES][16];
};

static ProfileRecord prof;
static unsigned short prof_sector[256];

static const unsigned int avatar_top[6] = { 0x7FD0FF, 0xA6E27A, 0xFFB45A, 0xE88AD8, 0xFF8A7A, 0xB7A2F0 };
static const unsigned int avatar_bot[6] = { 0x1A62B0, 0x2E8A2E, 0xC4600A, 0x9A2E90, 0xB02A1A, 0x5A3AA8 };

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static bool inside(int px, int py, int x, int y, int w, int h) { return px >= x && py >= y && px < x + w && py < y + h; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static bool seq(const char* a, const char* b) { int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }

static unsigned int hash_pw(const char* s) {        // djb2; 0 means "no password"
    if (!s[0]) return 0;
    unsigned int h = 5381;
    for (int i = 0; s[i]; i++) h = h * 33 + (unsigned char)s[i];
    return h ? h : 1;
}

static void prof_save() {
    if (!disk_present) return;
    for (int i = 0; i < 256; i++) prof_sector[i] = 0;
    unsigned char* src = (unsigned char*)&prof;
    unsigned char* dst = (unsigned char*)prof_sector;
    for (unsigned i = 0; i < sizeof(prof); i++) dst[i] = src[i];
    disk_write_sector(PROFILE_SECTOR, prof_sector);
}
static void prof_add(const char* name, const char* pw) {
    if (prof.count >= MAX_PROFILES) return;
    int i = prof.count++;
    scopy(prof.name[i], name, 16);
    prof.pwhash[i] = hash_pw(pw);
    prof.color[i] = i % 6;
}
static void prof_load() {
    bool ok = false;
    if (disk_present && disk_read_sector(PROFILE_SECTOR, prof_sector)) {
        unsigned char* src = (unsigned char*)prof_sector;
        unsigned char* dst = (unsigned char*)&prof;
        for (unsigned i = 0; i < sizeof(prof); i++) dst[i] = src[i];
        ok = prof.magic == PROFILE_MAGIC && prof.count >= 1 && prof.count <= MAX_PROFILES && prof.last < prof.count;
    }
    if (!ok) {                                 // first start: one profile with the old default name
        unsigned char* p = (unsigned char*)&prof;
        for (unsigned i = 0; i < sizeof(prof); i++) p[i] = 0;
        prof.magic = PROFILE_MAGIC;
        prof_add("AIE", "");
        prof.last = 0;
        prof_save();
    }
}
static void prof_remove(int idx) {
    for (int i = idx; i + 1 < (int)prof.count; i++) {
        prof.pwhash[i] = prof.pwhash[i + 1];
        prof.color[i] = prof.color[i + 1];
        scopy(prof.name[i], prof.name[i + 1], 16);
    }
    prof.count--;
    if (prof.last >= prof.count) prof.last = prof.count - 1;
}

// ---- drawing ----
#define TILE_W 150
#define TILE_GAP 12
#define TILE_H 168
#define TILES_Y 232

static void glass_button(int x, int y, int w, int h, const char* label, bool pressed) {
    gfx_blend_gv(x, y, w, h, pressed ? 0x5A86B8 : 0xCFE6FA, pressed ? 0x1E3E66 : 0x3E78B8, 200, 215, 4, 4);
    gfx_blend(x + 2, y + 1, w - 4, h / 2 - 1, 0xFFFFFF, pressed ? 20 : 60);
    gfx_blend(x + 3, y, w - 6, 1, 0xFFFFFF, 200);
    gfx_blend(x + 3, y + h - 1, w - 6, 1, 0x000000, 160);
    gfx_blend(x, y + 3, 1, h - 6, 0xFFFFFF, 120);
    gfx_blend(x + w - 1, y + 3, 1, h - 6, 0xFFFFFF, 120);
    gfx_text_glow(x + (w - gfx_text_width(label)) / 2, y + (h - 16) / 2 + (pressed ? 1 : 0), label, 0xFFFFFF);
}
static int tiles_x0(int n) {                       // n tiles (profiles + the "+" tile)
    int total = n * TILE_W + (n - 1) * TILE_GAP;
    return (gfx_w - total) / 2;
}
static void field(int x, int y, int w, const char* text, bool stars, bool focus) {
    gfx_blend_gv(x, y, w, 26, 0xFFFFFF, 0xDDE8F4, 235, 235, 3, 3);
    gfx_blend(x, y, w, 1, 0x000000, 140);
    gfx_blend(x, y + 25, w, 1, 0xFFFFFF, 160);
    gfx_blend(x, y, 1, 26, 0x000000, 110);
    gfx_blend(x + w - 1, y, 1, 26, 0x000000, 110);
    int n = slen(text);
    for (int i = 0; i < n; i++) gfx_char(x + 7 + i * 8, y + 5, stars ? '*' : (unsigned char)text[i], 0x10202F, -1);
    if (focus) gfx_vline(x + 7 + n * 8, y + 5, 16, 0x10202F);
}

// mode 0 = pick a profile, mode 1 = add-profile panel
static void lo_draw(int sel, int mode, const char* pw, const char* newname, const char* newpw, int focus, int pressed, bool badpw) {
    gfx_noclip();
    gfx_wallpaper_blit(0, 0, gfx_w, gfx_h);
    gfx_blend(0, 0, gfx_w, gfx_h, 0x000814, 60);                 // slightly darker so the glass reads well
    int cx = gfx_w / 2;
    gfx_icon(cx - 28, 96, vi_orb_pal, vi_orb_px, 56, 56);
    gfx_text_glow(cx - gfx_text_width("Welcome to XIE") / 2, 166, "Welcome to XIE", 0xFFFFFF);
    gfx_text_glow(cx - gfx_text_width("Choose a profile to log on") / 2, 190, "Choose a profile to log on", 0xDCEBFA);
    int n = (int)prof.count + (prof.count < MAX_PROFILES ? 1 : 0);
    int x0 = tiles_x0(n);
    for (int i = 0; i < n; i++) {
        int tx = x0 + i * (TILE_W + TILE_GAP), ty = TILES_Y;
        bool plus = i >= (int)prof.count;
        bool on = (i == sel) && mode == 0;
        if (on) {
            gfx_blend_gv(tx, ty, TILE_W, TILE_H, 0xCFE8FF, 0x5AA0E8, 110, 80, 5, 5);
            gfx_blend(tx + 4, ty, TILE_W - 8, 1, 0xFFFFFF, 190);
            gfx_blend(tx, ty + 4, 1, TILE_H - 8, 0xDFF0FF, 150);
            gfx_blend(tx + TILE_W - 1, ty + 4, 1, TILE_H - 8, 0xDFF0FF, 150);
            gfx_blend(tx + 4, ty + TILE_H - 1, TILE_W - 8, 1, 0xDFF0FF, 150);
        }
        int ax = tx + (TILE_W - 96) / 2, ay = ty + 14;
        if (plus) {
            gfx_blend_gv(ax, ay, 96, 96, 0xFFFFFF, 0xFFFFFF, 40, 15, 5, 5);
            gfx_blend(ax + 44, ay + 24, 8, 48, 0xFFFFFF, 200);
            gfx_blend(ax + 24, ay + 44, 48, 8, 0xFFFFFF, 200);
            const char* t = "Add profile";
            gfx_text_glow(tx + (TILE_W - gfx_text_width(t)) / 2, ty + 124, t, 0xFFFFFF);
        } else {
            int col = (int)prof.color[i] % 6;
            gfx_blend(ax - 2, ay - 2, 100, 100, 0xFFFFFF, 150);                    // light frame
            gfx_gradient_v(ax, ay, 96, 96, avatar_top[col], avatar_bot[col]);
            gfx_blend(ax, ay, 96, 40, 0xFFFFFF, 55);                                // gloss
            char ch = prof.name[i][0];
            if (ch >= 'a' && ch <= 'z') ch -= 32;
            gfx_char_scaled(ax + 48 - 16 + 2, ay + 48 - 32 + 2, (unsigned char)ch, 0x0B1B2B, 4);   // shadow
            gfx_char_scaled(ax + 48 - 16, ay + 48 - 32, (unsigned char)ch, 0xFFFFFF, 4);
            gfx_text_glow(tx + (TILE_W - gfx_text_width(prof.name[i])) / 2, ty + 120, prof.name[i], 0xFFFFFF);
            if (prof.pwhash[i]) { const char* t = "Password"; gfx_text(tx + (TILE_W - gfx_text_width(t)) / 2, ty + 140, t, 0xBFD8F0, -1); }
        }
    }
    int by = TILES_Y + TILE_H + 26;
    if (mode == 0) {
        if (sel < (int)prof.count) {
            if (prof.pwhash[sel]) {
                gfx_text_glow(cx - 150, by + 5, "Password:", 0xFFFFFF);
                field(cx - 70, by, 220, pw, true, true);
                glass_button(cx + 160, by, 80, 26, "Go", pressed == 1);
                if (badpw) gfx_text_glow(cx - gfx_text_width("That password is not correct.") / 2, by + 36, "That password is not correct.", 0xFFB0A0);
            } else {
                glass_button(cx - 60, by, 120, 30, "Log On", pressed == 1);
            }
            if (prof.count > 1) {
                const char* rm = "Remove profile";
                gfx_text_glow(cx - gfx_text_width(rm) / 2, by + 62, rm, pressed == 3 ? 0xFFFFFF : 0xBFD8F0);
            }
        } else {
            gfx_text_glow(cx - gfx_text_width("Press Enter to add a new profile") / 2, by + 6, "Press Enter to add a new profile", 0xDCEBFA);
        }
    } else {
        int px = cx - 190, py = by - 8, pw_ = 380, ph = 190;
        gfx_blend_gv(px, py, pw_, ph, 0x3C6EA8, 0x0C2038, 225, 240, 5, 5);
        gfx_blend(px + 3, py + 1, pw_ - 6, 40, 0xFFFFFF, 30);
        gfx_blend(px + 4, py, pw_ - 8, 1, 0xFFFFFF, 190);
        gfx_text_glow(px + 20, py + 14, "New profile", 0xFFFFFF);
        gfx_text_glow(px + 20, py + 56, "Name:", 0xFFFFFF);
        field(px + 130, py + 50, 220, newname, false, focus == 0);
        gfx_text_glow(px + 20, py + 94, "Password:", 0xFFFFFF);
        field(px + 130, py + 88, 220, newpw, true, focus == 1);
        gfx_text(px + 130, py + 118, "(optional, leave empty for none)", 0xBFD8F0, -1);
        glass_button(px + 100, py + 146, 80, 28, "Create", pressed == 4);
        glass_button(px + 200, py + 146, 80, 28, "Cancel", pressed == 5);
    }
    glass_button(24, gfx_h - 56, 130, 30, "Shut Down...", pressed == 2);
}

void gdlg_logon() {
    bool old_listen = mouse_listening;
    mouse_listening = true;
    prof_load();
    gfx_wallpaper_make();
    int sel = (int)prof.last;
    int mode = 0, focus = 0;
    char pw[16]; pw[0] = 0;
    char nn[16]; nn[0] = 0;
    char np[16]; np[0] = 0;
    bool badpw = false;
    gfx_cursor_show(true);
    lo_draw(sel, mode, pw, nn, np, focus, 0, badpw);
    gfx_flip();
    gfx_cursor_set(mouse_x, mouse_y);
    bool done = false;
    while (!done) {
        char c = read_key();
        if (c == 6) { gfx_cursor_set(mouse_x, mouse_y); continue; }
        if (c == 20 || c == 7) continue;
        bool redraw = false, shut = false, go = false, create = false, cancel = false, remove = false;
        int cx = gfx_w / 2;
        int n = (int)prof.count + (prof.count < MAX_PROFILES ? 1 : 0);
        int x0 = tiles_x0(n);
        int by = TILES_Y + TILE_H + 26;
        if (mode == 0) {
            if (c == '\n') { if (sel >= (int)prof.count) { mode = 1; focus = 0; nn[0] = 0; np[0] = 0; redraw = true; } else go = true; }
            else if (c == 3 || c == 1) { if (sel > 0) { sel--; pw[0] = 0; badpw = false; redraw = true; } }
            else if (c == 4 || c == 2) { if (sel < n - 1) { sel++; pw[0] = 0; badpw = false; redraw = true; } }
            else if (c == 16 || c == 127) { if (sel < (int)prof.count && prof.count > 1) remove = true; }
            else if (c == '\b') { int l = slen(pw); if (l > 0) { pw[l - 1] = 0; redraw = true; } }
            else if (c >= 32 && c < 127 && sel < (int)prof.count && prof.pwhash[sel]) { int l = slen(pw); if (l < 15) { pw[l] = c; pw[l + 1] = 0; badpw = false; redraw = true; } }
            else if (c == 5) {
                int mx = mouse_x, my = mouse_y;
                int hit = 0;
                for (int i = 0; i < n; i++) {
                    if (inside(mx, my, x0 + i * (TILE_W + TILE_GAP), TILES_Y, TILE_W, TILE_H)) {
                        if (i == sel && i < (int)prof.count && !prof.pwhash[i]) go = true;
                        else if (i == sel && i >= (int)prof.count) { mode = 1; focus = 0; nn[0] = 0; np[0] = 0; redraw = true; }
                        else if (i != sel) { sel = i; pw[0] = 0; badpw = false; redraw = true; }
                        break;
                    }
                }
                if (sel < (int)prof.count && !go && mode == 0) {
                    if (prof.pwhash[sel]) { if (inside(mx, my, cx + 160, by, 80, 26)) hit = 1; }
                    else if (inside(mx, my, cx - 60, by, 120, 30)) hit = 1;
                    if (prof.count > 1 && inside(mx, my, cx - 60, by + 58, 120, 24)) hit = 3;
                }
                if (inside(mx, my, 24, gfx_h - 56, 130, 30)) hit = 2;
                if (hit) {
                    lo_draw(sel, mode, pw, nn, np, focus, hit, badpw); gfx_flip();
                    while (mouse_prev_left) { gfx_cursor_set(mouse_x, mouse_y); asm volatile ("hlt"); }
                    mouse_moved = false;
                    if (hit == 1) go = true; else if (hit == 2) shut = true; else remove = true;
                }
            }
        } else {
            if (c == 27) cancel = true;
            else if (c == '\t') { focus = 1 - focus; redraw = true; }
            else if (c == '\n') { if (focus == 0 && nn[0]) { focus = 1; redraw = true; } else if (nn[0]) create = true; }
            else if (c == '\b') { char* s = focus == 0 ? nn : np; int l = slen(s); if (l > 0) { s[l - 1] = 0; redraw = true; } }
            else if (c >= 32 && c < 127) { char* s = focus == 0 ? nn : np; int l = slen(s); if (l < 15) { s[l] = c; s[l + 1] = 0; redraw = true; } }
            else if (c == 5) {
                int mx = mouse_x, my = mouse_y;
                int px = cx - 190, py = by - 8;
                int hit = 0;
                if (inside(mx, my, px + 130, py + 50, 220, 26)) { focus = 0; redraw = true; }
                else if (inside(mx, my, px + 130, py + 88, 220, 26)) { focus = 1; redraw = true; }
                else if (inside(mx, my, px + 100, py + 146, 80, 28)) hit = 4;
                else if (inside(mx, my, px + 200, py + 146, 80, 28)) hit = 5;
                if (hit) {
                    lo_draw(sel, mode, pw, nn, np, focus, hit, badpw); gfx_flip();
                    while (mouse_prev_left) { gfx_cursor_set(mouse_x, mouse_y); asm volatile ("hlt"); }
                    mouse_moved = false;
                    if (hit == 4) { if (nn[0]) create = true; } else cancel = true;
                }
            }
        }
        if (remove) {
            prof_remove(sel);
            if (sel >= (int)prof.count) sel = (int)prof.count - 1;
            pw[0] = 0; prof_save(); redraw = true;
        }
        if (create) {
            bool dup = false;
            for (int i = 0; i < (int)prof.count; i++) if (seq(prof.name[i], nn)) dup = true;
            if (!dup) { prof_add(nn, np); sel = (int)prof.count - 1; prof_save(); mode = 0; pw[0] = 0; redraw = true; }
            else { nn[0] = 0; redraw = true; }
        }
        if (cancel) { mode = 0; redraw = true; }
        if (go && sel < (int)prof.count) {
            if (prof.pwhash[sel] && hash_pw(pw) != prof.pwhash[sel]) { badpw = true; pw[0] = 0; beep(220, 8); redraw = true; }
            else done = true;
        }
        if (shut) {
            int r = gdlg_shutdown(0);
            if (r == 0) gdlg_shutdown_screen();
            else if (r == 1) gdlg_restart_screen();
            redraw = true;
        }
        if (redraw && !done) { lo_draw(sel, mode, pw, nn, np, focus, 0, badpw); gfx_flip(); gfx_cursor_set(mouse_x, mouse_y); }
    }
    scopy(gdlg_user, prof.name[sel], 16);
    prof.last = (unsigned int)sel;
    prof_save();
    beep(784, 8);
    mouse_listening = old_listen;
}
