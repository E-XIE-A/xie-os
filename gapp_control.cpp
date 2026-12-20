// XIE Settings (control panel): wallpaper, date and time, sound and mouse, and information about the system.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_fat.h"
#include "gfx_audio.h"
void shell_datetime(int* y, int* mo, int* d, int* h24, int* mi, int* s);

#ifdef UAPP_BUILD
// in the box: the settings live in the kernel; we keep a copy (refreshed from a checked snapshot) and ask the kernel to change them (UAS_SYS)
struct { int wp_preset, volume, mouse; char wp_path[128]; int tz_min, tz_dst, dark; } g_cfg;
static void cfg_sync() { const UaSys* u = u_sys(); g_cfg.dark = u->dark; g_cfg.tz_min = u->tz_min; g_cfg.tz_dst = u->tz_dst; g_cfg.wp_preset = u->wp_preset; g_cfg.volume = u->volume; g_cfg.mouse = u->mouse; for (int i = 0; i < 128; i++) g_cfg.wp_path[i] = u->wp_path[i]; }
static void shell_set_datetime(int y, int mo, int d, int h24, int mi) { u_set_time(y, mo, d, h24, mi); }
static void set_volume(int v) { u_set_volume(v); cfg_sync(); }
static void set_mouse(int v) { u_set_mouse(v); cfg_sync(); }
static void set_wall(int p) { u_set_wallpaper(p); cfg_sync(); }
static void set_look(int d) { u_set_look(d); cfg_sync(); }
static void set_tz(int m, int d) { u_set_tz(m, d); cfg_sync(); }
static void do_beep() { u_beep(880, 12); }
#define now_ticks() (u_sys()->ticks)
#define sound_card() (u_sys()->sound_card != 0)
#else
#include "gfx_cfg.h"
void shell_set_datetime(int y, int mo, int d, int h24, int mi);
void shell_set_timezone(int minutes_east, int dst);
extern int pointer_speed;
void apply_pointer_speed();
extern volatile unsigned int ticks;
extern char os_name[16];
void beep(unsigned int frequency, unsigned int hundredths);
static void cfg_sync() {}
static void set_volume(int v) { g_cfg.volume = v; audio_set_volume(v); cfg_save(); }
static void set_mouse(int v) { g_cfg.mouse = v; pointer_speed = v; apply_pointer_speed(); cfg_save(); }
static void set_wall(int p) { g_cfg.wp_preset = p; gfx_wallpaper_set_preset(p); cfg_save(); gwin_damage_all(); }
static void set_look(int d) { g_cfg.dark = d; gfx_dark = d != 0; if (g_cfg.wp_preset != 6) gfx_wallpaper_set_preset(g_cfg.wp_preset); cfg_save(); gwin_damage_all(); }
static void set_tz(int m, int d) { g_cfg.tz_min = m; g_cfg.tz_dst = d; shell_set_timezone(m, d); cfg_save(); }
static void do_beep() { beep(880, 12); }
#define now_ticks() ticks
#define sound_card() audio_card_found()
#endif

#define CW 640
#define CH 440
#define SIDE 150
enum { T_PERSON, T_TIME, T_ZONE, T_SOUND, T_ABOUT, T_COUNT };
static const char* const tab_name[T_COUNT] = { "Personalize", "Date and Time", "Time Zone", "Sound and Mouse", "About XIE" };
struct Zone { int min; const char* name; };
static const Zone zones[] = {
    { -720, "UTC-12  Baker Island" }, { -660, "UTC-11  Samoa" }, { -600, "UTC-10  Hawaii" }, { -540, "UTC-9  Alaska" }, { -480, "UTC-8  Pacific" },
    { -420, "UTC-7  Mountain" }, { -360, "UTC-6  Central" }, { -300, "UTC-5  Eastern" }, { -240, "UTC-4  Atlantic" }, { -180, "UTC-3  Brasilia" },
    { 0, "UTC+0  London / UTC" }, { 60, "UTC+1  Central Europe" }, { 120, "UTC+2  Eastern Europe" }, { 180, "UTC+3  Moscow" }, { 330, "UTC+5:30  India" },
    { 480, "UTC+8  China / Perth" }, { 540, "UTC+9  Japan / Korea" }, { 600, "UTC+10  Sydney" }, { 720, "UTC+12  New Zealand" } };
#define NZONES ((int)(sizeof(zones) / sizeof(zones[0])))
static int zone_index() { for (int i = 0; i < NZONES; i++) if (zones[i].min == g_cfg.tz_min) return i; return -1; }
static int tab = T_PERSON;
static int dt[5];                              // year, month, day, hour (24h), minute being edited
static char note[64];

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static int num(char* o, int v) { char t[12]; int n = 0, l = 0; if (v <= 0) t[n++] = '0'; while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) o[l++] = t[--n]; o[l] = 0; return l; }
static void say(const char* t) { scpy(note, t, 64); }

static void button(int x, int y, int w, int h, const char* t, bool on) {
    gfx_gradient_v(x, y, w, h, on ? 0xCFE3F7 : 0xFDFEFF, on ? 0xA9CBEE : 0xDCE6F2);
    gfx_rect(x, y, w, h, on ? 0x4A86C8 : 0x8CA2BD);
    gfx_text(x + (w - gfx_text_width(t)) / 2, y + (h - 16) / 2, t, 0x14202E, -1);
}

// colours used for the small previews of the wallpapers
static const unsigned int prev_top[6] = { 0x061C28, 0x0A2A6A, 0x083A22, 0x2A0F5A, 0x2B1055, 0x14181E };
static const unsigned int prev_bot[6] = { 0x30D0A0, 0x58A8F5, 0x6FD08A, 0xC07AE0, 0xFF9A55, 0x56627A };
static const char* const prev_name[6] = { "Aurora", "Blue", "Green", "Purple", "Sunset", "Graphite" };
#define TH_W 130
#define TH_H 80
static int th_x(int i) { return SIDE + 24 + (i % 3) * (TH_W + 12); }
static int th_y(int i) { return 70 + (i / 3) * (TH_H + 46); }

static void load_time() { int s; shell_datetime(&dt[0], &dt[1], &dt[2], &dt[3], &dt[4], &s); }
static const int dt_lo[5] = { 2000, 1, 1, 0, 0 };
static const int dt_hi[5] = { 2099, 12, 31, 23, 59 };
static const char* const dt_name[5] = { "Year", "Month", "Day", "Hour (0-23)", "Minute" };

static void ct_draw(GWin* w, int cx, int cy) {
    (void)w; cfg_sync();
    gfx_fill(cx, cy, CW, CH, 0xF6F9FD);
    gfx_gradient_v(cx, cy, SIDE, CH, 0xE4ECF6, 0xCBD9EC);
    gfx_vline(cx + SIDE - 1, cy, CH, 0xA9BBD2);
    for (int i = 0; i < T_COUNT; i++) {
        int y = cy + 16 + i * 36;
        if (i == tab) { gfx_fill(cx + 6, y, SIDE - 14, 30, 0xFFFFFF); gfx_rect(cx + 6, y, SIDE - 14, 30, 0x7DA2CE); }
        gfx_text(cx + 14, y + 7, tab_name[i], i == tab ? 0x14202E : 0x2A3A4C, -1);
    }
    int px = cx + SIDE;
    gfx_text_bold(px + 24, cy + 20, tab_name[tab], 0x1F3A5F, -1);
    if (tab == T_PERSON) {
        gfx_text(px + 24, cy + 44, "Choose a wallpaper:", 0x405060, -1);
        for (int i = 0; i < 6; i++) {
            int x = cx + th_x(i), y = cy + th_y(i);
            gfx_rect(x - 3, y - 3, TH_W + 6, TH_H + 6, g_cfg.wp_preset == i ? 0x2A7AD0 : 0xC4D0E0);
            if (g_cfg.wp_preset == i) gfx_rect(x - 2, y - 2, TH_W + 4, TH_H + 4, 0x2A7AD0);
            gfx_gradient_v(x, y, TH_W, TH_H, prev_top[i], prev_bot[i]);
            gfx_text(x + (TH_W - slen(prev_name[i]) * 8) / 2, y + TH_H + 6, prev_name[i], 0x14202E, -1);
        }
        gfx_text(px + 24, cy + 340, "Want your own picture? Open it in Pictures and", 0x405060, -1);
        gfx_text(px + 24, cy + 358, "press the Wallpaper button.", 0x405060, -1);
        if (g_cfg.wp_preset == 6) gfx_text(px + 24, cy + 384, g_cfg.wp_path, 0x1F5FA0, -1);
        gfx_text(px + 24, cy + 410, "Look:", 0x2A3A4C, -1);
        button(px + 80, cy + 402, 110, 28, "Dark Pro", g_cfg.dark != 0);
        button(px + 200, cy + 402, 110, 28, "Aero", g_cfg.dark == 0);
    } else if (tab == T_TIME) {
        for (int i = 0; i < 5; i++) {
            int y = cy + 64 + i * 44;
            gfx_text(px + 24, y + 6, dt_name[i], 0x2A3A4C, -1);
            button(px + 190, y, 30, 28, "-", false);
            char b[8]; num(b, dt[i]);
            gfx_fill(px + 226, y, 70, 28, 0xFFFFFF); gfx_rect(px + 226, y, 70, 28, 0x8CA2BD);
            gfx_text(px + 226 + (70 - slen(b) * 8) / 2, y + 6, b, 0x101820, -1);
            button(px + 302, y, 30, 28, "+", false);
        }
        button(px + 190, cy + 292, 142, 32, "Set the clock", true);
        gfx_text(px + 24, cy + 340, "This changes the computer's built-in clock.", 0x405060, -1);
        if (note[0]) gfx_text(px + 24, cy + 364, note, 0x1F5FA0, -1);
    } else if (tab == T_ZONE) {
        load_time();
        gfx_text(px + 24, cy + 62, "Where are you?", 0x2A3A4C, -1);
        int zi = zone_index();
        button(px + 24, cy + 90, 30, 28, "-", false);
        gfx_fill(px + 60, cy + 90, 250, 28, 0xFFFFFF); gfx_rect(px + 60, cy + 90, 250, 28, 0x8CA2BD);
        char zb[40]; if (zi >= 0) scpy(zb, zones[zi].name, 40); else { scpy(zb, "Custom zone", 40); }
        gfx_text(px + 66, cy + 96, zb, 0x101820, -1);
        button(px + 316, cy + 90, 30, 28, "+", false);
        gfx_text(px + 24, cy + 148, "Summer time (US rules):", 0x2A3A4C, -1);
        button(px + 232, cy + 142, 56, 28, g_cfg.tz_dst ? "On" : "Off", g_cfg.tz_dst != 0);
        char tb[32]; int n = 0; int hh = dt[3] % 12 == 0 ? 12 : dt[3] % 12;
        if (hh >= 10) tb[n++] = (char)('0' + hh / 10); tb[n++] = (char)('0' + hh % 10); tb[n++] = ':'; tb[n++] = (char)('0' + dt[4] / 10); tb[n++] = (char)('0' + dt[4] % 10); tb[n++] = ' '; tb[n++] = dt[3] >= 12 ? 'P' : 'A'; tb[n++] = 'M'; tb[n] = 0;
        gfx_text(px + 24, cy + 200, "The time here now:", 0x2A3A4C, -1);
        gfx_text_bold(px + 24, cy + 224, tb, 0x1F3A5F, -1);
        gfx_text(px + 24, cy + 280, "The computer's own clock stays on UTC. XIE adds", 0x405060, -1);
        gfx_text(px + 24, cy + 298, "your zone on top, so the time is right everywhere", 0x405060, -1);
        gfx_text(px + 24, cy + 316, "and web security checks always use true UTC.", 0x405060, -1);
    } else if (tab == T_SOUND) {
        gfx_text(px + 24, cy + 56, "Volume", 0x2A3A4C, -1);
        for (int i = 0; i < 16; i++) {
            int h = 8 + i * 2, x = px + 24 + i * 22, y = cy + 120 - h;
            gfx_fill(x, y, 16, h, i <= g_cfg.volume ? 0x3D82D0 : 0xD0DAE8);
            gfx_rect(x, y, 16, h, 0x7F9CC0);
        }
        { char b[16]; int n = num(b, g_cfg.volume); scpy(b + n, " / 15", 16 - n); gfx_text(px + 24, cy + 132, b, 0x405060, -1); }
        button(px + 24, cy + 160, 120, 28, "Play a beep", false);
        gfx_text(px + 24, cy + 224, "Mouse speed", 0x2A3A4C, -1);
        static const char* const sp[3] = { "Slow", "Normal", "Fast" };
        for (int i = 0; i < 3; i++) button(px + 24 + i * 110, cy + 252, 100, 30, sp[i], g_cfg.mouse == i);
        gfx_text(px + 24, cy + 320, "Sound needs a Sound Blaster 16 card (QEMU: -device sb16).", 0x6A7886, -1);
    } else {
        gfx_text_bold(px + 24, cy + 56, "XIE", 0x14202E, -1);
        gfx_text(px + 24, cy + 80, "A small operating system written from scratch", 0x405060, -1);
        gfx_text(px + 24, cy + 98, "with x86 assembly and C++.", 0x405060, -1);
        char b[64];
        gfx_text(px + 24, cy + 140, "Display", 0x2A3A4C, -1);           gfx_text(px + 150, cy + 140, "1024 x 768, 32-bit colour", 0x101820, -1);
        { unsigned s = now_ticks() / 100; int n = num(b, (int)(s / 3600)); scpy(b + n, "h ", 64 - n); n += 2; n += num(b + n, (int)((s / 60) % 60)); scpy(b + n, "m", 64 - n);
          gfx_text(px + 24, cy + 164, "Running for", 0x2A3A4C, -1); gfx_text(px + 150, cy + 164, b, 0x101820, -1); }
        gfx_text(px + 24, cy + 188, "Data drive", 0x2A3A4C, -1);
        if (fat_ok()) {
            int n = 0; scpy(b, fat_label()[0] ? fat_label() : "XIE Drive", 40); n = slen(b);
            scpy(b + n, ", FAT32, ", 64 - n); n = slen(b); n += num(b + n, (int)(fat_free_kb() / 1024)); scpy(b + n, " MB free", 64 - n);
            gfx_text(px + 150, cy + 188, b, 0x101820, -1);
        } else gfx_text(px + 150, cy + 188, "not found", 0xB04030, -1);
        gfx_text(px + 24, cy + 212, "Sound card", 0x2A3A4C, -1);  gfx_text(px + 150, cy + 212, sound_card() ? "Sound Blaster 16" : "not found", 0x101820, -1);
        gfx_text(px + 24, cy + 260, "Open Help from the Start menu to learn", 0x405060, -1);
        gfx_text(px + 24, cy + 278, "how to use everything.", 0x405060, -1);
    }
}

static bool ct_click(GWin* w, int x, int y) {
    (void)w; cfg_sync();
    note[0] = 0;
    if (x < SIDE) { int i = (y - 16) / 36; if (y >= 16 && i >= 0 && i < T_COUNT) { tab = i; if (tab == T_TIME) load_time(); } return true; }
    int px = SIDE;
    if (tab == T_PERSON) {
        for (int i = 0; i < 6; i++) if (x >= th_x(i) && x < th_x(i) + TH_W && y >= th_y(i) && y < th_y(i) + TH_H) {
            set_wall(i);
        }
        if (y >= 402 && y < 430) { if (x >= px + 80 && x < px + 190) set_look(1); else if (x >= px + 200 && x < px + 310) set_look(0); }
    } else if (tab == T_TIME) {
        for (int i = 0; i < 5; i++) {
            int by = 64 + i * 44;
            if (y >= by && y < by + 28) {
                if (x >= px + 190 && x < px + 220) { if (--dt[i] < dt_lo[i]) dt[i] = dt_hi[i]; }
                if (x >= px + 302 && x < px + 332) { if (++dt[i] > dt_hi[i]) dt[i] = dt_lo[i]; }
            }
        }
        if (x >= px + 190 && x < px + 332 && y >= 292 && y < 324) { shell_set_datetime(dt[0], dt[1], dt[2], dt[3], dt[4]); say("The clock was set."); gwin_damage_all(); }
    } else if (tab == T_ZONE) {
        int zi = zone_index();
        if (y >= 90 && y < 118 && x >= px + 24 && x < px + 54) { zi = zi <= 0 ? NZONES - 1 : zi - 1; set_tz(zones[zi].min, g_cfg.tz_dst); }
        if (y >= 90 && y < 118 && x >= px + 316 && x < px + 346) { zi = zi < 0 || zi >= NZONES - 1 ? 0 : zi + 1; set_tz(zones[zi].min, g_cfg.tz_dst); }
        if (y >= 142 && y < 170 && x >= px + 232 && x < px + 288) set_tz(g_cfg.tz_min, g_cfg.tz_dst ? 0 : 1);
    } else if (tab == T_SOUND) {
        if (y >= 60 && y < 126 && x >= px + 24 && x < px + 24 + 16 * 22) {
            int v = (x - px - 24) / 22; if (v > 15) v = 15;
            set_volume(v);
        }
        if (x >= px + 24 && x < px + 144 && y >= 160 && y < 188) do_beep();
        for (int i = 0; i < 3; i++) if (x >= px + 24 + i * 110 && x < px + 124 + i * 110 && y >= 252 && y < 282) {
            set_mouse(i);
        }
    }
    return true;
}
static bool ct_key(GWin* w, int key) {
    (void)w;
    if (key == 1 && tab > 0) { tab--; if (tab == T_TIME) load_time(); return true; }
    if (key == 2 && tab < T_COUNT - 1) { tab++; if (tab == T_TIME) load_time(); return true; }
    return false;
}
static void ct_init(GWin* w) { (void)w; cfg_sync(); tab = T_PERSON; note[0] = 0; load_time(); }
static bool ct_tick(GWin* w) { (void)w; return tab == T_ABOUT || tab == T_ZONE; }

const GApp gapp_control = { "Settings", icon16_settings, CW, CH, ct_init, ct_draw, ct_click, 0, 0, ct_key, ct_tick, 0 };
