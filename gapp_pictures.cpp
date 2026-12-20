// XIE Pictures: a picture viewer for .bmp (8/24/32-bit) and .jpg/.jpeg (baseline) files on the data drive.
// Left / Right (or the Prev / Next buttons) show the other pictures in the same folder.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_fat.h"
#include "gfx_jpeg.h"
#include "gfx_assets.h"
#ifndef UAPP_BUILD
#include "gfx_cfg.h"
#endif

static int PW = 800, PH = 560;                 // client size: changes when the window is maximised or resized
#define BAR 34
#ifdef UAPP_BUILD
// ring 3: the picture and the file live on the app's own heap (the app has an 8 MB box), so the biggest picture is smaller
#define IMG_W 1280                               // biggest picture the SAFE viewer decodes: 1280 x 880
#define IMG_H 880
static unsigned int* IMG = 0;                    // decoded pixels (4.3 MB)
static unsigned char* FBUF = 0;                  // the file itself (up to 1.5 MB)
#define FMAX (1536u * 1024)
#else
#define IMG_W 2048                               // biggest picture we decode: 2048 x 1536
#define IMG_H 1536
static unsigned int* const IMG = (unsigned int*)0x2C00000;       // decoded pixels (12 MB)
static unsigned char* const FBUF = (unsigned char*)0x3900000;    // the file itself (up to 4 MB)
#define FMAX (4u * 1024 * 1024)
#endif

static FatEntry list[128];                       // pictures in the folder being viewed
static int nlist = 0, idx = -1;
static unsigned int folder = 0;
static int iw = 0, ih = 0;                       // size of the decoded picture (0 = nothing shown)
static char err[64];
static char req_name[64]; static unsigned int req_dir = 0; static bool req_on = false;
static char req_path[128], dir_path[128];       // folder of the picture, e.g. "/Pictures" (for the wallpaper setting)

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static char low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool has_ext(const char* n, const char* e) { int a = slen(n), b = slen(e); if (a < b) return false; for (int i = 0; i < b; i++) if (low(n[a - b + i]) != e[i]) return false; return true; }
static bool is_picture(const char* n) { return has_ext(n, ".bmp") || has_ext(n, ".jpg") || has_ext(n, ".jpeg"); }
static int num(char* o, unsigned v) { char t[12]; int n = 0, l = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) o[l++] = t[--n]; o[l] = 0; return l; }
static int cmp(const char* a, const char* b) { while (*a && low(*a) == low(*b)) { a++; b++; } return (unsigned char)low(*a) - (unsigned char)low(*b); }

static unsigned int rd32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }

static bool decode_bmp(const unsigned char* d, unsigned int n) {
    if (n < 54 || d[0] != 'B' || d[1] != 'M') return false;
    unsigned int off = rd32(d + 10), dib = rd32(d + 14);
    int w = (int)rd32(d + 18), h = (int)rd32(d + 22);
    int bpp = d[28] | (d[29] << 8);
    unsigned int comp = rd32(d + 30), colors = rd32(d + 46);
    bool topdown = h < 0; if (h < 0) h = -h;
    if (dib < 40 || w <= 0 || h <= 0 || (comp != 0 && !(comp == 3 && bpp == 32))) { scpy(err, "This kind of BMP is not supported", 64); return false; }
    if (w > IMG_W || h > IMG_H) { scpy(err, "The picture is bigger than the viewer allows", 64); return false; }
    if (bpp != 8 && bpp != 24 && bpp != 32) { scpy(err, "Only 8, 24 and 32-bit BMP files work", 64); return false; }
    unsigned int stride = (((unsigned)w * (unsigned)bpp + 31) / 32) * 4;
    if ((unsigned long long)off + (unsigned long long)stride * (unsigned)h > n || (bpp == 8 && (unsigned long long)14 + dib + 1024 > n)) { scpy(err, "The BMP file is cut short", 64); return false; }
    const unsigned char* pal = d + 14 + dib;
    if (bpp == 8 && colors == 0) colors = 256;
    for (int y = 0; y < h; y++) {
        const unsigned char* row = d + off + stride * (unsigned)(topdown ? y : h - 1 - y);
        unsigned int* o = IMG + y * IMG_W;
        for (int x = 0; x < w; x++) {
            unsigned int r, g, b;
            if (bpp == 24) { b = row[x * 3]; g = row[x * 3 + 1]; r = row[x * 3 + 2]; }
            else if (bpp == 32) { b = row[x * 4]; g = row[x * 4 + 1]; r = row[x * 4 + 2]; }
            else { unsigned i = row[x]; if (i >= colors) i = 0; b = pal[i * 4]; g = pal[i * 4 + 1]; r = pal[i * 4 + 2]; }
            o[x] = (r << 16) | (g << 8) | b;
        }
    }
    iw = w; ih = h;
    return true;
}

static bool decode_entry(const FatEntry& e);
static void show(int i) {
    iw = ih = 0; err[0] = 0;
    if (i < 0 || i >= nlist) return;
    idx = i;
    decode_entry(list[i]);
}
static bool decode_entry(const FatEntry& e) {
    iw = ih = 0;
    if (e.size > FMAX) { scpy(err, "The file is too big for the viewer", 64); return false; }
    FatCursor c = { 0, 0, 0 };
    int got = e.size ? fat_read(&c, e.cluster, e.size, 0, FBUF, e.size) : 0;
    if (got != (int)e.size || got < 4) { scpy(err, "Could not read the file", 64); return false; }
    if (FBUF[0] == 0xFF && FBUF[1] == 0xD8) {
        int w = 0, h = 0;
        if (jpeg_decode(FBUF, (unsigned)got, IMG, IMG_W, IMG_W, IMG_H, &w, &h)) { iw = w; ih = h; }
        else scpy(err, "Cannot show this JPEG (progressive or too big)", 64);
    } else if (!decode_bmp(FBUF, (unsigned)got)) {
        if (!err[0]) scpy(err, "Not a picture XIE can show", 64);
    }
    return iw > 0;
}
#ifndef UAPP_BUILD
bool pictures_wallpaper_from_path(const char* path) {           // used at start-up for a picture wallpaper
    FatEntry e;
    if (!fat_ok() || !fat_resolve(path, &e) || (e.attr & FAT_DIR)) return false;
    if (!decode_entry(e)) return false;
    gfx_wallpaper_from_pixels(IMG, iw, ih, IMG_W);
    iw = ih = 0;
    return true;
}
#endif
static void open_in_folder(unsigned int dir, const char* name) {
    folder = dir; nlist = 0; idx = -1;
    static FatEntry all[256];
    int n = fat_list(dir, all, 256);
    for (int i = 0; i < n && nlist < 128; i++) if (!(all[i].attr & FAT_DIR) && is_picture(all[i].name)) list[nlist++] = all[i];
    for (int i = 1; i < nlist; i++) { FatEntry v = list[i]; int j = i - 1; while (j >= 0 && cmp(list[j].name, v.name) > 0) { list[j + 1] = list[j]; j--; } list[j + 1] = v; }
    int at = 0;
    for (int i = 0; i < nlist; i++) if (cmp(list[i].name, name) == 0) at = i;
    show(at);
}
#ifdef UAPP_BUILD
void ua_app_open(const char* path) {                             // the kernel hands over a picture file name (from the Files app)
    char dp[128]; scpy(dp, path, 128);
    int n = slen(dp); while (n > 1 && dp[n - 1] == '/') dp[--n] = 0;
    int s = n; while (s > 0 && dp[s - 1] != '/') s--;
    scpy(req_name, dp + s, 64);
    dp[s > 1 ? s - 1 : 1] = 0; if (s <= 1) { dp[0] = '/'; dp[1] = 0; }
    FatEntry e; if (!fat_resolve(dp, &e)) return;
    req_dir = e.cluster; scpy(req_path, dp, 128); req_on = true;
    if (IMG) { scpy(dir_path, req_path, 128); req_on = false; open_in_folder(req_dir, req_name); }
}
#else
bool r3_pictures_request(const char* dirpath, const char* name);    // gapp_r3_apps.cpp: true when the ring 3 viewer takes the file
void pictures_request_file(unsigned int dir, const char* name, const char* dirpath) {
    if (r3_pictures_request(dirpath, name)) return;
    req_dir = dir; scpy(req_name, name, 64); scpy(req_path, dirpath, 128); req_on = true;
}
#endif
static void take_request() { if (!req_on) return; req_on = false; scpy(dir_path, req_path, 128); open_in_folder(req_dir, req_name); }

static void step(int d) { if (nlist > 1) show((idx + d + nlist) % nlist); }

static void button(int x, int y, int w, const char* t) {
    gfx_gradient_v(x, y, w, 24, 0xFDFEFF, 0xDCE6F2); gfx_rect(x, y, w, 24, 0x8CA2BD);
    gfx_text(x + (w - gfx_text_width(t)) / 2, y + 4, t, 0x14202E, -1);
}
static void pv_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy + BAR, PW, PH - BAR, 0x0F1620);
    gfx_gradient_v(cx, cy, PW, BAR, 0xF4F8FD, 0xDCE6F2); gfx_hline(cx, cy + BAR - 1, PW, 0xA9BBD2);
    button(cx + 8, cy + 5, 64, "Prev"); button(cx + 78, cy + 5, 64, "Next"); button(cx + PW - 120, cy + 5, 112, "Wallpaper");
    if (idx >= 0 && idx < nlist) {
        char t[120]; int n = 0;
        n += num(t, (unsigned)idx + 1); t[n++] = '/'; n += num(t + n, (unsigned)nlist); t[n++] = ' '; t[n++] = ' ';
        scpy(t + n, list[idx].name, 60); n += slen(t + n);
        if (iw) { t[n++] = ' '; t[n++] = ' '; t[n++] = '('; n += num(t + n, (unsigned)iw); t[n++] = 'x'; n += num(t + n, (unsigned)ih); t[n++] = ')'; t[n] = 0; }
        gfx_text(cx + 160, cy + 9, t, 0x203040, -1);
    } else gfx_text(cx + 160, cy + 9, "Open a picture from the Files app", 0x203040, -1);
    if (iw) {
        int vw = PW - 16, vh = PH - BAR - 16, dw, dh;
        if (iw * vh > ih * vw) { dw = vw; dh = ih * vw / iw; } else { dh = vh; dw = iw * vh / ih; }
        if (dw > iw * 4) { dw = iw * 4; dh = ih * 4; }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        gfx_blit_scaled(cx + (PW - dw) / 2, cy + BAR + (PH - BAR - dh) / 2, dw, dh, IMG, iw, ih, IMG_W);
    } else {
        const char* m = err[0] ? err : (nlist ? "" : "There are no pictures to show");
        gfx_text(cx + PW / 2 - slen(m) * 4, cy + PH / 2, m, 0xFFB0A0, -1);
    }
}
static bool pv_click(GWin* w, int x, int y) {
    (void)w;
    if (y < BAR && y >= 5 && y < 29) {
        if (x >= 8 && x < 72) step(-1); else if (x >= 78 && x < 142) step(1);
        else if (x >= PW - 120 && x < PW - 8 && iw && idx >= 0) {              // use this picture as the desktop wallpaper
#ifdef UAPP_BUILD
            char full[128]; scpy(full, dir_path, 128);
            if (full[0] && full[slen(full) - 1] != '/') { int l = slen(full); full[l] = '/'; full[l + 1] = 0; }
            { int l = slen(full); scpy(full + l, list[idx].name, 128 - l); }
            u_wallpaper(IMG, iw, ih, IMG_W, full);                       // the kernel checks the picture and the name, then sets the wallpaper
#else
            gfx_wallpaper_from_pixels(IMG, iw, ih, IMG_W);
            g_cfg.wp_preset = 6;
            scpy(g_cfg.wp_path, dir_path, 128);
            if (dir_path[0] && dir_path[slen(dir_path) - 1] != '/') { int l = slen(g_cfg.wp_path); g_cfg.wp_path[l] = '/'; g_cfg.wp_path[l + 1] = 0; }
            int l = slen(g_cfg.wp_path); scpy(g_cfg.wp_path + l, list[idx].name, 128 - l);
            cfg_save();
            gwin_damage_all();
#endif
        }
        return true;
    }
    return false;
}
static bool pv_key(GWin* w, int key) {
    (void)w;
    if (key == 3 || key == 'p' || key == 'P') { step(-1); return true; }
    if (key == 4 || key == 'n' || key == 'N' || key == ' ') { step(1); return true; }
    return false;
}
static void pv_init(GWin* w) {
    (void)w; iw = ih = 0; err[0] = 0; nlist = 0; idx = -1;
#ifdef UAPP_BUILD
    if (!IMG) { IMG = (unsigned int*)kmalloc(IMG_W * IMG_H * 4); FBUF = (unsigned char*)kmalloc(FMAX); }
    if (!IMG || !FBUF) { scpy(err, "Out of memory", 64); return; }
#endif
    take_request();
}
static bool pv_tick(GWin* w) { (void)w; if (req_on) { take_request(); return true; } return false; }

static void pv_resize(GWin*, int cw, int ch) { PW = cw; PH = ch; }
const GApp gapp_pictures = { "Pictures", icon16_files, 800, 560, pv_init, pv_draw, pv_click, 0, 0, pv_key, pv_tick, 0, pv_resize };
