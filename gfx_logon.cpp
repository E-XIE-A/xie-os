// gfx_logon.cpp : the Vista-style log-on screen with several profiles.
//   * Profiles are saved in the LAST sector of disk.img (sector 2047), so they survive a restart.
//   * Each profile has a name, a colour, and an optional password. Passwords are never stored: only an Argon2id hash with a random
//     per-profile salt (slow and memory-hard on purpose, so guessing is expensive). Old djb2 hashes are upgraded on the first good log-on.
//   * The list is saved to /System/profiles.dat on the data drive (so a USB stick works on its own) and, when present, to disk.img too.
//   * After 3 wrong passwords the log-on locks for 1, 2, 4 ... 32 seconds (brute-force brake).
//   * Click a profile (or use the arrow keys) and press Enter to log on. The "+" tile adds a new profile.
#include "gfx.h"
#include "gfx_cfg.h"
#include "gfx_assets.h"
#include "gfx_dlg.h"
#include "gfx_vista.h"
#include "gfx_fat.h"
#include "gfx_crypto.h"
#include "gfx_vol.h"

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
    unsigned int pwhash[MAX_PROFILES];       // 0 = no password, PW_ARGON = Argon2id hash in key[], anything else = OLD djb2 hash (upgraded on log-on)
    unsigned int color[MAX_PROFILES];        // index into avatar_color[]
    char name[MAX_PROFILES][16];
    unsigned char salt[MAX_PROFILES][16];    // random per profile
    unsigned char key[MAX_PROFILES][32];     // Argon2id(password, salt)
};
#define PW_ARGON 0xA2A2A2A2u
#define PW_KIB    4096                       // 4 MB of memory ...
#define PW_PASSES 4                          // ... and 4 passes per guess

static ProfileRecord prof;
static unsigned short prof_sector[256];

static const unsigned int avatar_top[6] = { 0x7FD0FF, 0xA6E27A, 0xFFB45A, 0xE88AD8, 0xFF8A7A, 0xB7A2F0 };
static const unsigned int avatar_bot[6] = { 0x1A62B0, 0x2E8A2E, 0xC4600A, 0x9A2E90, 0xB02A1A, 0x5A3AA8 };

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static bool inside(int px, int py, int x, int y, int w, int h) { return px >= x && py >= y && px < x + w && py < y + h; }
static void scopy(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static bool seq(const char* a, const char* b) { int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i]; }

static unsigned int hash_pw(const char* s) {        // the OLD djb2 hash (only used to recognise and upgrade old profiles)
    if (!s[0]) return 0;
    unsigned int h = 5381;
    for (int i = 0; s[i]; i++) h = h * 33 + (unsigned char)s[i];
    return h ? h : 1;
}
static void pw_set(int i, const char* pw) {         // give profile i a password (empty = none): fresh random salt + Argon2id
    for (int k = 0; k < 16; k++) prof.salt[i][k] = 0;
    for (int k = 0; k < 32; k++) prof.key[i][k] = 0;
    if (!pw[0]) { prof.pwhash[i] = 0; return; }
    crypto_random(prof.salt[i], 16);
    if (crypto_password_hash(prof.key[i], pw, (size_t)slen(pw), prof.salt[i], PW_KIB, PW_PASSES) == 0) prof.pwhash[i] = PW_ARGON;
    else prof.pwhash[i] = hash_pw(pw);               // heap exhausted (should never happen): fall back rather than lock the user out
}
static bool pw_verify(int i, const char* pw) {      // true when pw is right for profile i (constant-time compare)
    if (!prof.pwhash[i]) return true;
    if (prof.pwhash[i] != PW_ARGON) {                // old profile: check the old hash once, then upgrade it to Argon2id
        if (hash_pw(pw) != prof.pwhash[i]) return false;
        pw_set(i, pw); return true;
    }
    unsigned char k[32];
    if (crypto_password_hash(k, pw, (size_t)slen(pw), prof.salt[i], PW_KIB, PW_PASSES) != 0) return false;
    int ok = crypto_equal(k, prof.key[i], 32);
    crypto_secure_wipe(k, sizeof(k));
    return ok != 0;
}
static unsigned int fails = 0, lock_until = 0;       // brute-force brake: see the log-on loop

static void prof_save() {
    if (fat_ok()) { unsigned int c; fat_mkdir(fat_root(), "System", &c); fat_write_file("/System/profiles.dat", (const char*)&prof, (unsigned)sizeof(prof)); }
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
    pw_set(i, pw);
    prof.color[i] = i % 6;
}
static void prof_load() {
    bool ok = false;
    unsigned int got = 0; static char fbuf[sizeof(ProfileRecord) + 8];
    if (fat_ok() && fat_read_file("/System/profiles.dat", fbuf, sizeof(fbuf), &got) && got == sizeof(prof)) {
        for (unsigned i = 0; i < sizeof(prof); i++) ((unsigned char*)&prof)[i] = (unsigned char)fbuf[i];
        ok = prof.magic == PROFILE_MAGIC && prof.count >= 1 && prof.count <= MAX_PROFILES && prof.last < prof.count;
    }
    if (!ok && disk_present && disk_read_sector(PROFILE_SECTOR, prof_sector)) {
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
    // The file came from the drive, so treat every field as untrusted: names must end, avatar colours must be a valid index (there are 6),
    // and the failed-attempt counter must not be a leftover from a different run.
    for (unsigned i = 0; i < MAX_PROFILES; i++) {
        prof.name[i][15] = 0;
        if (prof.color[i] >= 6) prof.color[i] = (unsigned char)(i % 6);
    }
    if (prof.last >= prof.count) prof.last = 0;
}
static void prof_remove(int idx) {
    vol_remove_user(prof.name[idx]);                    // an encrypted data drive: this user's key goes too (the last key is never removed)
    for (int i = idx; i + 1 < (int)prof.count; i++) {
        prof.pwhash[i] = prof.pwhash[i + 1];
        for (int k = 0; k < 16; k++) prof.salt[i][k] = prof.salt[i + 1][k];
        for (int k = 0; k < 32; k++) prof.key[i][k] = prof.key[i + 1][k];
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

// Dark Pro helpers: a flat rounded box with a 1px border
static void dk_box(int x, int y, int w, int h, unsigned int fill, unsigned int border) {
    gfx_blend_gv(x, y, w, h, border, border, 255, 255, 4, 4);
    gfx_blend_gv(x + 1, y + 1, w - 2, h - 2, fill, fill, 255, 255, 3, 3);
}
static void shadow_rings(int x, int y, int w, int h, int n) {          // soft drop shadow: stacked translucent rounded rects
    for (int k = n; k >= 1; k--) gfx_blend_gv(x - k, y - k + 4, w + 2 * k, h + 2 * k, 0x000814, 0x000814, 8, 8, 5, 5);
}
static void glow_rings(int x, int y, int w, int h) {                    // blue glow for the focused / default control
    if (gfx_dark) return;
    for (int k = 3; k >= 1; k--) gfx_blend_gv(x - k, y - k, w + 2 * k, h + 2 * k, 0x58A8F0, 0x58A8F0, 70 / k, 70 / k, 5, 5);
}
static void glass_panel(int x, int y, int w, int h, int a0, int a1) {  // centered glass panel with rounded corners and a subtle highlight
    if (gfx_dark) { dk_box(x, y, w, h, 0x0E1114, 0x2A323A); return; }
    shadow_rings(x, y, w, h, 12);
    gfx_blend_gv(x, y, w, h, 0x6A9CD4, 0x10284A, a0, a1, 5, 5);
    gfx_blend_gv(x + 3, y + 1, w - 6, 40, 0xFFFFFF, 0xFFFFFF, 26, 0, 4, 0);
    gfx_blend(x + 5, y, w - 10, 1, 0xFFFFFF, 170);
    gfx_blend(x + 5, y + h - 1, w - 10, 1, 0x000000, 140);
    gfx_blend(x, y + 5, 1, h - 10, 0xFFFFFF, 80);
    gfx_blend(x + w - 1, y + 5, 1, h - 10, 0xFFFFFF, 80);
}
// glass button for the dark log-on screen; "focus" = default button (blue glow)
static void glass_button(int x, int y, int w, int h, const char* label, bool pressed, bool focus = false) {
    if (gfx_dark) {
        dk_box(x, y, w, h, pressed ? 0x2A323A : 0x171C22, focus ? 0xC8CDD4 : 0x2A323A);
        gfx_text(x + (w - gfx_text_width(label)) / 2, y + (h - 16) / 2 + (pressed ? 1 : 0), label, 0xE6E9ED, -1);
        return;
    }
    if (focus && !pressed) glow_rings(x, y, w, h);
    gfx_blend_gv(x, y, w, h, pressed ? 0x4A74A8 : 0x9CC4EE, pressed ? 0x1A3860 : 0x2E64A8, 235, 245, 4, 4);
    gfx_blend(x + 2, y + 1, w - 4, h / 2 - 1, 0xFFFFFF, pressed ? 14 : 38);
    gfx_blend(x + 3, y + 1, w - 6, 1, 0xFFFFFF, pressed ? 70 : 170);
    unsigned int bc = focus ? 0xBFE0FF : 0x0A1830;
    gfx_blend(x + 3, y, w - 6, 1, bc, focus ? 220 : 170);
    gfx_blend(x + 3, y + h - 1, w - 6, 1, bc, focus ? 220 : 170);
    gfx_blend(x, y + 3, 1, h - 6, bc, focus ? 220 : 170);
    gfx_blend(x + w - 1, y + 3, 1, h - 6, bc, focus ? 220 : 170);
    gfx_text_glow(x + (w - gfx_text_width(label)) / 2, y + (h - 16) / 2 + (pressed ? 1 : 0), label, 0xFFFFFF);
}
static int tiles_x0(int n) {                       // n tiles (profiles + the "+" tile)
    int total = n * TILE_W + (n - 1) * TILE_GAP;
    return (gfx_w - total) / 2;
}
static void field(int x, int y, int w, const char* text, bool stars, bool focus) {
    if (gfx_dark) {
        dk_box(x, y, w, 26, 0x0B0D10, focus ? 0xC8CDD4 : 0x2A323A);
        int n2 = slen(text);
        for (int i = 0; i < n2; i++) gfx_char(x + 7 + i * 8, y + 5, stars ? '*' : (unsigned char)text[i], 0xE6E9ED, -1);
        if (focus) gfx_vline(x + 7 + n2 * 8, y + 5, 16, 0xC8CDD4);
        return;
    }
    if (focus) glow_rings(x, y, w, 26);
    gfx_blend_gv(x, y, w, 26, 0xFFFFFF, 0xE2ECF8, 245, 245, 3, 3);
    unsigned int bc = focus ? 0x2F75B0 : 0x0A1830;
    gfx_blend(x + 3, y, w - 6, 1, bc, focus ? 240 : 150);
    gfx_blend(x + 3, y + 25, w - 6, 1, focus ? bc : 0xFFFFFF, focus ? 240 : 170);
    gfx_blend(x, y + 3, 1, 20, bc, focus ? 240 : 130);
    gfx_blend(x + w - 1, y + 3, 1, 20, bc, focus ? 240 : 130);
    gfx_blend(x + 2, y + 1, w - 4, 1, 0x000000, 28);                   // inner top shade
    int n = slen(text);
    for (int i = 0; i < n; i++) gfx_char(x + 7 + i * 8, y + 5, stars ? '*' : (unsigned char)text[i], 0x10202F, -1);
    if (focus) gfx_vline(x + 7 + n * 8, y + 5, 16, 0x10202F);
}

// mode 0 = pick a profile, mode 1 = add-profile panel
static void lo_draw(int sel, int mode, const char* pw, const char* newname, const char* newpw, int focus, int pressed, bool badpw) {
    gfx_noclip();
    gfx_wallpaper_blit(0, 0, gfx_w, gfx_h);
    if (!gfx_dark) gfx_blend(0, 0, gfx_w, gfx_h, 0x000814, 70);   // darker veil so the glass reads well
    int cx = gfx_w / 2;
    int n = (int)prof.count;                                     // one computer, your profiles only: no "add profile" tile
    int x0 = tiles_x0(n);
    int by = TILES_Y + TILE_H + 26;
    {   // the big centered glass panel behind everything
        int pwid = n * TILE_W + (n - 1) * TILE_GAP + 80;
        if (pwid < 560) pwid = 560;
        int ptop = 60, pbot = (mode == 1) ? by + 214 : by + 110;
        glass_panel(cx - pwid / 2, ptop, pwid, pbot - ptop, 120, 150);
    }
    if (gfx_dark) {
        for (int k = 0; k < 3; k++) gfx_char_scaled(cx - 60 + k * 44, 84, (unsigned char)"XIE"[k], 0xE6E9ED, 3);   // big XIE (8x16 glyph at 3x)
        const char* sub = prof.count > 1 ? "Choose a profile to log on" : "Log on to continue";
        gfx_text(cx - gfx_text_width(sub) / 2, 150, sub, 0x8A939E, -1);
    } else {
    gfx_icon(cx - 28, 82, vi_orb_pal, vi_orb_px, 56, 56);
    gfx_text_glow(cx - gfx_text_width("Welcome to XIE") / 2, 150, "Welcome to XIE", 0xFFFFFF);
    gfx_text_glow(cx - gfx_text_width("Choose a profile to log on") / 2, 176, "Choose a profile to log on", 0xDCEBFA);
    }
    for (int i = 0; i < n; i++) {
        int tx = x0 + i * (TILE_W + TILE_GAP), ty = TILES_Y;
        bool plus = i >= (int)prof.count;
        bool on = (i == sel) && mode == 0;
        if (on && gfx_dark) dk_box(tx, ty, TILE_W, TILE_H, 0x161B21, 0x47515D);
        else if (on) {
            for (int k = 3; k >= 1; k--) gfx_blend_gv(tx - k, ty - k, TILE_W + 2 * k, TILE_H + 2 * k, 0x58A8F0, 0x58A8F0, 22 / k + 6, 22 / k + 6, 5, 5);
            gfx_blend_gv(tx, ty, TILE_W, TILE_H, 0xBFE0FF, 0x4A8CD8, 105, 80, 5, 5);
            gfx_blend(tx + 4, ty, TILE_W - 8, 1, 0xFFFFFF, 190);
            gfx_blend(tx, ty + 4, 1, TILE_H - 8, 0xDFF0FF, 150);
            gfx_blend(tx + TILE_W - 1, ty + 4, 1, TILE_H - 8, 0xDFF0FF, 150);
            gfx_blend(tx + 4, ty + TILE_H - 1, TILE_W - 8, 1, 0xDFF0FF, 150);
        }
        int ax = tx + (TILE_W - 96) / 2, ay = ty + 14;
        if (plus) {
            gfx_blend_gv(ax - 2, ay - 2, 100, 100, 0xFFFFFF, 0xFFFFFF, 60, 40, 5, 5);
            gfx_blend_gv(ax, ay, 96, 96, 0x5A8CC8, 0x1E4478, 120, 150, 4, 4);
            gfx_blend(ax + 44, ay + 24, 8, 48, 0xFFFFFF, 210);
            gfx_blend(ax + 24, ay + 44, 48, 8, 0xFFFFFF, 210);
            const char* t = "Add profile";
            gfx_text_glow(tx + (TILE_W - gfx_text_width(t)) / 2, ty + 124, t, 0xFFFFFF);
        } else if (gfx_dark) {
            dk_box(ax, ay, 96, 96, 0x1A2026, 0x2A323A);
            char ch2 = prof.name[i][0]; if (ch2 >= 'a' && ch2 <= 'z') ch2 -= 32;
            gfx_char_scaled(ax + 48 - 16, ay + 48 - 32, (unsigned char)ch2, 0xC8CDD4, 4);
            gfx_text(tx + (TILE_W - gfx_text_width(prof.name[i])) / 2, ty + 120, prof.name[i], 0xE6E9ED, -1);
            if (prof.pwhash[i]) { const char* t = "Password"; gfx_text(tx + (TILE_W - gfx_text_width(t)) / 2, ty + 140, t, 0x6B7480, -1); }
        } else {
            int col = (int)prof.color[i] % 6;
            gfx_blend_gv(ax - 3, ay - 3, 102, 102, 0xFFFFFF, 0xDCEBFA, 190, 150, 5, 5);   // light frame
            gfx_gradient_v(ax, ay, 96, 96, avatar_top[col], avatar_bot[col]);
            gfx_blend(ax, ay, 96, 38, 0xFFFFFF, 34);                                // subtle sheen
            gfx_blend(ax, ay + 95, 96, 1, 0x000000, 60);
            char ch = prof.name[i][0];
            if (ch >= 'a' && ch <= 'z') ch -= 32;
            gfx_char_scaled(ax + 48 - 16 + 2, ay + 48 - 32 + 2, (unsigned char)ch, 0x0B1B2B, 4);   // shadow
            gfx_char_scaled(ax + 48 - 16, ay + 48 - 32, (unsigned char)ch, 0xFFFFFF, 4);
            gfx_text_glow(tx + (TILE_W - gfx_text_width(prof.name[i])) / 2, ty + 120, prof.name[i], 0xFFFFFF);
            if (prof.pwhash[i]) { const char* t = "Password"; gfx_text_glow(tx + (TILE_W - gfx_text_width(t)) / 2, ty + 140, t, 0xBFD8F0); }
        }
    }
    if (mode == 0) {
        if (sel < (int)prof.count) {
            if (prof.pwhash[sel]) {
                gfx_text_glow(cx - 150, by + 5, "Password:", 0xFFFFFF);
                field(cx - 70, by, 220, pw, true, true);
                glass_button(cx + 160, by, 80, 26, "Go", pressed == 1, true);
                if (badpw) {
                    const char* e = "That password is not correct.";
                    int ew = gfx_text_width(e) + 36, ex = cx - ew / 2;
                    if (gfx_dark) { dk_box(ex, by + 32, ew, 26, 0x2A1519, 0x7A2B33); gfx_text(ex + 28, by + 37, e, 0xE6B8BC, -1); } else {
                    gfx_blend_gv(ex, by + 32, ew, 26, 0xFF9080, 0xB02818, 110, 140, 5, 5);   // error pill
                    gfx_blend(ex + 4, by + 32, ew - 8, 1, 0xFFD0C8, 180);
                    gfx_blend(ex + 4, by + 57, ew - 8, 1, 0x400800, 150);
                    gfx_blend_gv(ex + 8, by + 38, 14, 14, 0xFFFFFF, 0xFFD8D0, 230, 230, 5, 5);
                    gfx_char(ex + 11, by + 37, '!', 0xB02818, -1);
                    gfx_text_glow(ex + 28, by + 37, e, 0xFFE8E4);
                    }
                }
            } else {
                glass_button(cx - 60, by, 120, 30, "Log On", pressed == 1, true);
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
        glass_panel(px, py, pw_, ph, 215, 240);
        gfx_text_glow(px + 20, py + 14, "New profile", 0xFFFFFF);
        gfx_blend(px + 16, py + 36, pw_ - 32, 1, 0xFFFFFF, 50);
        gfx_text_glow(px + 20, py + 56, "Name:", 0xFFFFFF);
        field(px + 130, py + 50, 220, newname, false, focus == 0);
        gfx_text_glow(px + 20, py + 94, "Password:", 0xFFFFFF);
        field(px + 130, py + 88, 220, newpw, true, focus == 1);
        gfx_text_glow(px + 62, py + 118, "(optional, leave empty for none)", 0xBFD8F0);
        glass_button(px + 100, py + 146, 80, 28, "Create", pressed == 4, true);
        glass_button(px + 200, py + 146, 80, 28, "Cancel", pressed == 5);
    }
    glass_button(24, gfx_h - 56, 130, 30, "Shut Down...", pressed == 2);
}

// Opens an encrypted data drive with the password just typed at log-on, then mounts it (it could not be mounted while locked).
static void drive_unlock_for(const char* name, const char* pw) {
    if (vol_state() != 1 || !pw[0]) return;
    if (vol_unlock(name, pw) == 0) { fat_mount(); cfg_init(); }
}
// Checks a user's log-on password for the Terminal (driveenc). 0 = right, 1 = no such user, 2 = wrong, 3 = locked for a moment, 4 = that user has no password.
int logon_check_password(const char* name, const char* pw) {
    int me = -1;
    for (unsigned i = 0; i < prof.count; i++) if (seq(prof.name[i], name)) me = (int)i;
    if (me < 0) return 1;
    if (!prof.pwhash[me]) return 4;
    if (ticks < lock_until) return 3;
    if (!pw_verify(me, pw)) {
        if (++fails >= 3) { unsigned int sec = 1u << (fails - 3 > 5 ? 5 : fails - 3); lock_until = ticks + 100 * sec; }
        return 2;
    }
    fails = 0; lock_until = 0;
    return 0;
}

// ---- passwd: change the password of the profile that is logged on (called by the Terminal's "passwd") ----
// Returns 0 = changed, 1 = no such profile, 2 = old password wrong, 3 = locked for a moment (too many wrong tries),
// 4 = the new password is empty (a password-less account is not allowed from here), 5 = the data drive's key could not be re-sealed (nothing changed).
int logon_change_password(const char* oldpw, const char* newpw) {
    int me = -1;
    for (unsigned i = 0; i < prof.count; i++) if (seq(prof.name[i], gdlg_user)) me = (int)i;
    if (me < 0) return 1;
    if (ticks < lock_until) return 3;
    if (prof.pwhash[me] && !pw_verify(me, oldpw)) {
        if (++fails >= 3) { unsigned int sec = 1u << (fails - 3 > 5 ? 5 : fails - 3); lock_until = ticks + 100 * sec; }
        return 2;
    }
    if (!newpw[0]) return 4;
    fails = 0; lock_until = 0;
    if (vol_rewrap(gdlg_user, oldpw, newpw) >= 3) return 5;       // an encrypted data drive keeps its key under the password: re-seal it first
    pw_set(me, newpw);                  // fresh random salt, new Argon2id key
    prof_save();
    return 0;
}

void gdlg_logon() {
    bool old_listen = mouse_listening;
    mouse_listening = true;
    prof_load();
    cfg_apply_wallpaper();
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
        int n = (int)prof.count;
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
            if (prof.pwhash[sel] && ticks < lock_until) { badpw = true; pw[0] = 0; beep(220, 8); redraw = true; }      // locked: do not even check
            else if (prof.pwhash[sel] && !pw_verify(sel, pw)) {
                badpw = true; crypto_secure_wipe(pw, sizeof(pw)); beep(220, 8); redraw = true;
                if (++fails >= 3) { unsigned int s = 1u << (fails - 3 > 5 ? 5 : fails - 3); lock_until = ticks + 100 * s; }   // 1,2,4,..32 s
            } else {
                fails = 0; lock_until = 0;
                drive_unlock_for(prof.name[sel], pw);          // encrypted data drive: the same password opens it
                crypto_secure_wipe(pw, sizeof(pw)); prof_save(); done = true;
            }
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
    // (no beep when logging on)
    mouse_listening = old_listen;
}
