// Reads and writes /System/settings.txt: one "name=value" per line.
#include "gfx.h"
#include "gfx_cfg.h"
#include "gfx_fat.h"
#include "gfx_audio.h"
#include "gfx_win.h"

extern int pointer_speed;               // kernel.cpp
void apply_pointer_speed();             // kernel.cpp
void shell_set_timezone(int minutes_east, int dst);    // gfx_shell.cpp
bool pictures_wallpaper_from_path(const char* path);   // gapp_pictures.cpp

XieCfg g_cfg;

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static int toint(const char* s) { int v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return v; }
static int num(char* o, int v) { char t[12]; int n = 0, l = 0; if (v <= 0) t[n++] = '0'; while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) o[l++] = t[--n]; o[l] = 0; return l; }

void cfg_init() {
    g_cfg.wp_preset = 0; g_cfg.wp_path[0] = 0; g_cfg.volume = audio_volume(); g_cfg.mouse = pointer_speed; scpy(g_cfg.assist_name, "ARC", 16);
    g_cfg.tz_min = 0; g_cfg.tz_dst = 0; g_cfg.dark = 1;
    static char text[1024];
    unsigned int got = 0;
    if (fat_ok() && fat_read_file("/System/settings.txt", text, sizeof(text) - 1, &got)) {
        text[got] = 0;
        for (int pos = 0; pos < (int)got;) {
            int end = pos; while (end < (int)got && text[end] != '\n') end++;
            char line[160]; int n = 0;
            for (int i = pos; i < end && n < 159; i++) if (text[i] != '\r') line[n++] = text[i];
            line[n] = 0;
            char* eq = line; while (*eq && *eq != '=') eq++;
            if (*eq == '=') {
                *eq++ = 0;
                if (!slen(line)) {}
                else if (line[0] == 't') { bool neg = eq[0] == '-'; int v = toint(eq + (neg ? 1 : 0)); g_cfg.tz_min = neg ? -v : v; }     // timezone=-420
                else if (line[0] == 'l') g_cfg.dark = toint(eq) ? 1 : 0;                     // look=1
                else if (line[0] == 'd') g_cfg.tz_dst = toint(eq) ? 1 : 0;                  // dst=1
                else if (line[0] == 'a') { if (eq[0]) scpy(g_cfg.assist_name, eq, 16); }  // assistant
                else if (line[0] == 'w' && line[1] == 'a' && line[2] == 'l' && line[3] == 'l' && line[4] == 'p' && line[5] == 'a' && line[6] == 'p' && line[7] == 'e' && line[8] == 'r' && line[9] == 'p') scpy(g_cfg.wp_path, eq, 128);   // wallpaperpath
                else if (line[0] == 'w') g_cfg.wp_preset = toint(eq);                      // wallpaper
                else if (line[0] == 'v') g_cfg.volume = toint(eq);                         // volume
                else if (line[0] == 'm') g_cfg.mouse = toint(eq);                          // mouse
            }
            pos = end + 1;
        }
    }
    if (g_cfg.volume < 0 || g_cfg.volume > 15) g_cfg.volume = 12;
    if (g_cfg.mouse < 0 || g_cfg.mouse > 2) g_cfg.mouse = 1;
    if (g_cfg.wp_preset < 0 || g_cfg.wp_preset > 6) g_cfg.wp_preset = 0;
    g_cfg.wp_preset = 0; g_cfg.dark = 1; g_cfg.wp_path[0] = 0;     // the look of XIE is fixed: Dark Pro, its own wallpaper (old saved choices are ignored)
    if (g_cfg.tz_min < -720 || g_cfg.tz_min > 840) { g_cfg.tz_min = 0; g_cfg.tz_dst = 0; }
    gfx_dark = g_cfg.dark != 0;
    shell_set_timezone(g_cfg.tz_min, g_cfg.tz_dst);
    audio_set_volume(g_cfg.volume);
    pointer_speed = g_cfg.mouse; apply_pointer_speed();
}

bool cfg_save() {
    if (!fat_ok()) return false;
    char t[440]; int n = 0;
    scpy(t, "wallpaper=", 300); n = slen(t); n += num(t + n, g_cfg.wp_preset); t[n++] = '\n';
    scpy(t + n, "wallpaperpath=", 300 - n); n += slen(t + n); scpy(t + n, g_cfg.wp_path, 300 - n); n += slen(t + n); t[n++] = '\n';
    scpy(t + n, "volume=", 300 - n); n += slen(t + n); n += num(t + n, g_cfg.volume); t[n++] = '\n';
    scpy(t + n, "mouse=", 300 - n); n += slen(t + n); n += num(t + n, g_cfg.mouse); t[n++] = '\n';
    scpy(t + n, "assistant=", 300 - n); n += slen(t + n); scpy(t + n, g_cfg.assist_name, 300 - n); n += slen(t + n); t[n++] = '\n';
    scpy(t + n, "timezone=", 400 - n); n += slen(t + n); if (g_cfg.tz_min < 0) t[n++] = '-'; n += num(t + n, g_cfg.tz_min < 0 ? -g_cfg.tz_min : g_cfg.tz_min); t[n++] = '\n';
    scpy(t + n, "dst=", 400 - n); n += slen(t + n); n += num(t + n, g_cfg.tz_dst); t[n++] = '\n';
    scpy(t + n, "look=", 400 - n); n += slen(t + n); n += num(t + n, g_cfg.dark); t[n++] = '\n';
    unsigned int c; fat_mkdir(fat_root(), "System", &c);
    return fat_write_file("/System/settings.txt", t, (unsigned)n);
}

void cfg_apply_wallpaper() {
    static bool applied = false;
    if (applied) return;
    applied = true;
    if (g_cfg.wp_preset == 6 && g_cfg.wp_path[0]) { if (pictures_wallpaper_from_path(g_cfg.wp_path)) return; g_cfg.wp_preset = 0; }
    gfx_wallpaper_set_preset(g_cfg.wp_preset == 6 ? 0 : g_cfg.wp_preset);
}
