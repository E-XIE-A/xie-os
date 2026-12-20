// XIE Media Player (Vista style): library table, playlists, search, seek bar, volume, live spectrum visualizer.
// Plays the .wav files of the media disk through the Sound Blaster 16 driver in gfx_audio.cpp.
//
// Layout (all coordinates are relative to the top-left of the window's client area, 940 x 610):
//   nav bar   y 0..44      back/forward, tabs, search box
//   body      y 44..528    sidebar (x 0..171), track table (x 171..725), "Now Playing" panel (x 725..940)
//   visualizer y 372..528  under the table
//   transport y 528..610   seek bar, time, shuffle/repeat/stop/prev/play/next, volume
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_audio.h"
#include "gfx_assets.h"
#include "gfx_video.h"

extern volatile unsigned int ticks;

#define CW 940
#define CH 610
#define NAV_H 44
#define TRANS_Y 528
#define SB_W 171
#define LIST_X 171
#define LIST_W 554
#define PANEL_X 725
#define HDR_Y 44
#define HDR_H 28
#define ROW0 72
#define ROW_H 30
#define ROWS 10
#define VIZ_Y 372

// colours
#define COL_BODY   0x0B1A30
#define COL_SIDE   0x0C1D36
#define COL_TEXT   0xDCE8F8
#define COL_DIM    0x8CA6C6
#define COL_ACCENT 0x4AA8F8
#define COL_ROW_A  0x0E2240
#define COL_ROW_B  0x112848

// ---------------- state (there is only one Media Player window) ----------------
enum { TAB_NOW = 0, TAB_LIB = 1, TAB_PLAY = 2, TAB_VIDEO = 3, TAB_PIC = 4 };
static const char* const tab_name[5] = { "Now Playing", "Library", "Playlists", "Videos", "Pictures" };

static bool g_open = false;
static int  g_tab = TAB_LIB;
static int  g_sort = 0;              // 0 disk order, 1 title, 2 artist, 3 album, 4 length
static int  g_pl = -1;               // playlist filter, -1 = all songs
static char g_search[24];
static int  g_slen = 0;
static bool g_sfocus = false;
static int  g_view[MEDIA_MAX];       // track numbers shown in the table, in display order
static int  g_nview = 0;
static int  g_sel = 0;               // selected row in g_view
static int  g_scroll = 0;            // first visible row
static bool g_shuffle = false, g_repeat = false;
static int  g_drag = 0;              // 1 = dragging the seek bar, 2 = dragging the volume
static int  g_drag_x = 0;
static int  g_msg = 0;               // last AUDIO_* error
static bool g_auto = false;          // a track started here is playing, so go on when it ends
static int  g_cx = 0, g_cy = 0;      // screen position of the client area (set by every draw)
static unsigned char g_lv[16];       // smoothed spectrum bars
static unsigned int g_rng = 12345;
// video: decoded pictures live in high RAM (the kernel's own memory must stay below 0xA0000, see gapp_paint.cpp)
#ifdef UAPP_BUILD
static unsigned int* vframe = 0;                                  // the picture being shown (VID_MAX_W x VID_MAX_H), from the app's own heap
static unsigned int* vthumb = 0;                                  // preview picture for the side panel
#else
static unsigned int* const vframe = (unsigned int*)0x2A00000;    // the picture being shown (VID_MAX_W x VID_MAX_H)
static unsigned int* const vthumb = (unsigned int*)0x2B00000;    // preview picture for the side panel
#endif
static VideoInfo g_vi;               // info of the video being played
static int  g_vshown = -1;           // picture number currently in vframe (-1 = none yet)
static int  g_vkind = 0;             // which kind the table lists: 0 music, 1 videos
static int  g_pkind = 0;             // kind of the last track started here (0 music, 1 video)
static int  g_thumb_track = -1;      // which video vthumb holds
static VideoInfo g_thumb_vi;

// ---------------- little helpers ----------------
static int isq(int v) { int r = 0; while ((r + 1) * (r + 1) <= v) r++; return r; }

static void disc(int cx, int cy, int r, unsigned top, unsigned bot) {
    for (int dy = -r; dy <= r; dy++) {
        int dx = isq(r * r - dy * dy);
        gfx_hline(cx - dx, cy + dy, 2 * dx + 1, gfx_mix(top, bot, (dy + r) * 256 / (2 * r + 1)));
    }
}
static void ring(int cx, int cy, int r, unsigned c) {
    int x = r, y = 0, e = 1 - r;
    while (x >= y) {
        gfx_pixel(cx + x, cy + y, c); gfx_pixel(cx - x, cy + y, c); gfx_pixel(cx + x, cy - y, c); gfx_pixel(cx - x, cy - y, c);
        gfx_pixel(cx + y, cy + x, c); gfx_pixel(cx - y, cy + x, c); gfx_pixel(cx + y, cy - x, c); gfx_pixel(cx - y, cy - x, c);
        y++;
        if (e < 0) e += 2 * y + 1; else { x--; e += 2 * (y - x) + 1; }
    }
}
static void line(int x0, int y0, int x1, int y1, unsigned c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    while (true) {
        gfx_pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
static void put2(char* o, unsigned v) { o[0] = (char)('0' + (v / 10) % 10); o[1] = (char)('0' + v % 10); }
static int time_str(char* out, unsigned s) {            // m:ss
    unsigned m = s / 60; s %= 60;
    int n = 0;
    if (m >= 10) out[n++] = (char)('0' + (m / 10) % 10);
    out[n++] = (char)('0' + m % 10);
    out[n++] = ':';
    put2(out + n, s); n += 2;
    out[n] = 0;
    return n;
}
static void text_clip(int x, int y, const char* s, int maxch, unsigned col, bool bold) {
    char buf[40];
    int n = 0;
    while (s[n] && n < maxch && n < 38) { buf[n] = s[n]; n++; }
    if (s[n] && n >= 3) { buf[n - 1] = '.'; buf[n - 2] = '.'; buf[n - 3] = '.'; }   // too long: end with ...
    buf[n] = 0;
    if (bold) gfx_text_bold(x, y, buf, col, -1); else gfx_text(x, y, buf, col, -1);
}
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int cmp_nocase(const char* a, const char* b) {
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return (int)(unsigned char)lower(*a) - (int)(unsigned char)lower(*b);
}
static bool contains_nocase(const char* hay, const char* needle) {
    if (!needle[0]) return true;
    for (int i = 0; hay[i]; i++) {
        int k = 0;
        while (needle[k] && hay[i + k] && lower(hay[i + k]) == lower(needle[k])) k++;
        if (!needle[k]) return true;
    }
    return false;
}

static const unsigned short STAR[11] = { 0x020, 0x020, 0x070, 0x7FF, 0x3FE, 0x1FC, 0x0F8, 0x1FC, 0x18C, 0x306, 0x202 };
static void star(int x, int y, unsigned c) {
    for (int r = 0; r < 11; r++) for (int b = 0; b < 11; b++) if (STAR[r] & (1 << (10 - b))) gfx_pixel(x + b, y + r, c);
}
static void stars(int x, int y, int n, int gap) {
    for (int i = 0; i < 5; i++) star(x + i * gap, y, i < n ? 0xF2C233 : 0x3A4C68);
}

static void glyph_play(int cx, int cy, int h, unsigned c) {          // right-pointing triangle, h = height
    int w = h * 7 / 8;
    for (int i = 0; i < w; i++) gfx_vline(cx - w / 2 + i, cy - (h / 2) * (w - i) / w, 2 * ((h / 2) * (w - i) / w) + 1, c);
}
static void glyph_bars(int cx, int cy, int h, unsigned c) { int bw = h / 3; gfx_fill(cx - bw - bw / 2, cy - h / 2, bw, h, c); gfx_fill(cx + bw / 2, cy - h / 2, bw, h, c); }
static void glyph_stop(int cx, int cy, int h, unsigned c) { gfx_fill(cx - h / 2, cy - h / 2, h, h, c); }
static void glyph_prev(int cx, int cy, int h, unsigned c) { gfx_fill(cx - h / 2, cy - h / 2, 3, h, c); for (int i = 0; i < h * 3 / 4; i++) gfx_vline(cx + h / 2 - i - 2, cy - (h / 2) * (h * 3 / 4 - i) / (h * 3 / 4), 2 * ((h / 2) * (h * 3 / 4 - i) / (h * 3 / 4)) + 1, c); }
static void glyph_next(int cx, int cy, int h, unsigned c) { gfx_fill(cx + h / 2 - 2, cy - h / 2, 3, h, c); for (int i = 0; i < h * 3 / 4; i++) gfx_vline(cx - h / 2 + i + 1, cy - (h / 2) * (h * 3 / 4 - i) / (h * 3 / 4), 2 * ((h / 2) * (h * 3 / 4 - i) / (h * 3 / 4)) + 1, c); }
static void glyph_shuffle(int cx, int cy, unsigned c) {
    line(cx - 7, cy - 4, cx + 6, cy + 4, c); line(cx - 7, cy + 4, cx + 6, cy - 4, c);
    line(cx + 6, cy + 4, cx + 2, cy + 4, c); line(cx + 6, cy + 4, cx + 6, cy + 0, c);
    line(cx + 6, cy - 4, cx + 2, cy - 4, c); line(cx + 6, cy - 4, cx + 6, cy - 0, c);
}
static void glyph_repeat(int cx, int cy, unsigned c) {
    gfx_hline(cx - 7, cy - 4, 13, c); gfx_hline(cx - 7, cy + 4, 13, c);
    gfx_vline(cx - 7, cy - 4, 9, c); gfx_vline(cx + 6, cy - 4, 4, c); gfx_vline(cx + 6, cy + 1, 4, c);
    line(cx + 6, cy + 1, cx + 3, cy - 1, c); line(cx + 6, cy + 1, cx + 9, cy - 1, c);
}
static void glyph_speaker(int cx, int cy, unsigned c) {
    gfx_fill(cx - 7, cy - 3, 4, 7, c);
    for (int i = 0; i < 6; i++) gfx_vline(cx - 3 + i, cy - 3 - i, 7 + 2 * i, c);
    ring(cx + 4, cy, 5, c); ring(cx + 4, cy, 8, c);
    gfx_fill(cx - 12, cy - 12, 1, 1, c);
}

static void round_btn(int cx, int cy, int r, bool lit) {
    disc(cx, cy, r, lit ? 0x4A7AB0 : 0x35557F, lit ? 0x162E52 : 0x0E2040);
    gfx_blend(cx - r / 2, cy - r + 2, r, r / 2, 0xFFFFFF, 26);
    ring(cx, cy, r, 0x9DBEE6);
}

// ---------------- the library view (filter + sort) ----------------
static bool row_visible(int t) {
    const MediaEntry* e = media_entry(t);
    if (!e) return false;
    if ((e->kind == 1) != (g_vkind == 1)) return false;          // Videos tab lists videos, the other tabs list music
    if (g_pl >= 0 && !(e->playlists & (1 << g_pl))) return false;
    if (g_slen && !(contains_nocase(e->title, g_search) || contains_nocase(e->artist, g_search) || contains_nocase(e->album, g_search))) return false;
    return true;
}
static int cmp_tracks(int a, int b) {
    const MediaEntry* x = media_entry(a); const MediaEntry* y = media_entry(b);
    if (g_sort == 1) return cmp_nocase(x->title, y->title);
    if (g_sort == 2) { int c = cmp_nocase(x->artist, y->artist); return c ? c : cmp_nocase(x->title, y->title); }
    if (g_sort == 3) { int c = cmp_nocase(x->album, y->album); return c ? c : cmp_nocase(x->title, y->title); }
    if (g_sort == 4) return (int)x->seconds - (int)y->seconds;
    return a - b;
}
static void rebuild_view() {
    int keep = (g_sel >= 0 && g_sel < g_nview) ? g_view[g_sel] : -1;
    g_nview = 0;
    for (int t = 0; t < media_count(); t++) if (row_visible(t)) g_view[g_nview++] = t;
    for (int i = 1; i < g_nview; i++) {                       // insertion sort (a handful of tracks only)
        int v = g_view[i], j = i - 1;
        while (j >= 0 && cmp_tracks(g_view[j], v) > 0) { g_view[j + 1] = g_view[j]; j--; }
        g_view[j + 1] = v;
    }
    g_sel = 0;
    for (int i = 0; i < g_nview; i++) if (g_view[i] == keep) g_sel = i;
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + ROWS) g_scroll = g_sel - ROWS + 1;
    if (g_scroll < 0 || g_nview <= ROWS) g_scroll = 0;
}

// ---------------- album art ----------------
static void album_art(int x, int y, int w, int h, const char* album, int scale) {
    static const unsigned pal[5][2] = { {0x62D062, 0x1C7430}, {0x5AA0E8, 0x1A4C8E}, {0xB070E0, 0x502A8E}, {0xF0A050, 0xA04A18}, {0x50D0C0, 0x147C74} };
    int idx = 0;
    if (cmp_nocase(album, "Dino Disco") != 0) { unsigned hsh = 7; for (int i = 0; album[i]; i++) hsh = hsh * 31 + (unsigned char)album[i]; idx = 1 + (int)(hsh % 4); }
    gfx_gradient_v(x, y, w, h, pal[idx][0], pal[idx][1]);
    gfx_blend(x, y, w, h / 3, 0xFFFFFF, 22);
    gfx_sprite_scaled(x + (w - 20 * scale) / 2, y + (h - 16 * scale) / 2, logo_dino, 20, 16, scale);
    gfx_rect(x, y, w, h, 0xA8D8F0);
}

// ---------------- drawing ----------------
static int current_info_track() {                 // the track the right panel talks about
    int t = audio_track();
    if (t >= 0) return t;
    if (g_sel >= 0 && g_sel < g_nview) return g_view[g_sel];
    return -1;
}

static int tab_x(int i) {                         // left edge of tab i
    int x = 96;
    for (int k = 0; k < i; k++) x += gfx_text_width(tab_name[k]) + 30;
    return x;
}

static void draw_nav(int cx, int cy) {
    gfx_gradient_v(cx, cy, CW, NAV_H, 0x1B3E6A, 0x0F2547);
    gfx_blend(cx, cy, CW, NAV_H / 2, 0xFFFFFF, 14);
    gfx_hline(cx, cy + NAV_H - 1, CW, 0x050E1C);
    // back / forward
    round_btn(cx + 28, cy + 22, 12, true);
    line(cx + 31, cy + 17, cx + 24, cy + 22, 0xFFFFFF); line(cx + 24, cy + 22, cx + 31, cy + 27, 0xFFFFFF); line(cx + 30, cy + 17, cx + 23, cy + 22, 0xFFFFFF); line(cx + 23, cy + 22, cx + 30, cy + 27, 0xFFFFFF);
    round_btn(cx + 56, cy + 22, 12, false);
    line(cx + 53, cy + 17, cx + 60, cy + 22, 0xC0D4EC); line(cx + 60, cy + 22, cx + 53, cy + 27, 0xC0D4EC);
    for (int i = 0; i < 5; i++) {
        int x = tab_x(i);
        bool on = (g_tab == i);
        gfx_text(cx + x, cy + 14, tab_name[i], on ? 0xFFFFFF : 0x9CB8D8, -1);
        if (on) { gfx_text(cx + x + 1, cy + 14, tab_name[i], 0xFFFFFF, -1); gfx_fill(cx + x - 4, cy + NAV_H - 5, gfx_text_width(tab_name[i]) + 8, 3, COL_ACCENT); }
    }
    // search box
    int sx = cx + 760, sy = cy + 9, sw = 160, sh = 26;
    gfx_blend_gv(sx, sy, sw, sh, g_sfocus ? 0x2C5A92 : 0x0A1830, g_sfocus ? 0x1E4276 : 0x16305A, 235, 235, 12, 12);
    gfx_rect(sx, sy, sw, sh, g_sfocus ? 0x7AB8F8 : 0x4A74A8);
    ring(sx + 15, sy + 11, 5, 0xDCE8F8); line(sx + 19, sy + 15, sx + 23, sy + 19, 0xDCE8F8); line(sx + 18, sy + 15, sx + 22, sy + 19, 0xDCE8F8);
    if (g_slen) text_clip(sx + 32, sy + 5, g_search, 15, 0xFFFFFF, false);
    else gfx_text(sx + 32, sy + 5, "Search", 0xC8DAF0, -1);
    if (g_sfocus) gfx_vline(sx + 32 + g_slen * 8, sy + 5, 15, 0xFFFFFF);
}

static void draw_sidebar(int cx, int cy) {
    gfx_fill(cx, cy + NAV_H, SB_W, TRANS_Y - NAV_H, COL_SIDE);
    gfx_vline(cx + SB_W - 1, cy + NAV_H, TRANS_Y - NAV_H, 0x050E1C);
    gfx_text_bold(cx + 20, cy + 60, "Library", 0xFFFFFF, -1);
    disc(cx + 31, cy + 94, 7, 0xC0C8D0, 0x606C78); disc(cx + 31, cy + 94, 2, 0x0C1D36, 0x0C1D36);
    gfx_text(cx + 48, cy + 86, "Music", g_tab == TAB_LIB || g_tab == TAB_PLAY ? 0xFFFFFF : COL_TEXT, -1);
    disc(cx + 31, cy + 121, 7, 0xFFA040, 0xC85A10); glyph_play(cx + 32, cy + 121, 8, 0xFFFFFF);
    gfx_text(cx + 48, cy + 113, "Videos", g_tab == TAB_VIDEO ? 0xFFFFFF : COL_TEXT, -1);
    if (g_tab == TAB_VIDEO) return;                  // the sorting links and playlists belong to music
    static const char* const sub[3] = { "Songs", "Artist", "Album" };
    for (int i = 0; i < 3; i++) {
        bool on = (g_tab == TAB_LIB && g_pl < 0 && g_sort == (i == 0 ? 1 : i + 1)) || (i == 0 && g_tab == TAB_LIB && g_pl < 0 && g_sort == 0);
        gfx_text(cx + 20, cy + 142 + i * 26, sub[i], on ? COL_ACCENT : COL_TEXT, -1);
        if (on) gfx_text(cx + 21, cy + 142 + i * 26, sub[i], COL_ACCENT, -1);
    }
    gfx_text_bold(cx + 20, cy + 232, "Playlists", 0xFFFFFF, -1);
    for (int i = 0; i < media_playlist_count(); i++) {
        bool on = (g_pl == i);
        text_clip(cx + 20, cy + 262 + i * 26, media_playlist_name(i), 17, on ? COL_ACCENT : COL_TEXT, on);
    }
}

static void draw_table(int cx, int cy) {
    int x0 = cx + LIST_X;
    gfx_fill(x0, cy + NAV_H, LIST_W, TRANS_Y - NAV_H, COL_BODY);
    // header
    gfx_gradient_v(x0, cy + HDR_Y, LIST_W, HDR_H, 0x16335A, 0x0F2442);
    gfx_hline(x0, cy + HDR_Y + HDR_H - 1, LIST_W, 0x050E1C);
    static const struct { int x; const char* name; int sort; } cols[6] = {
        { 10, "#", 0 }, { 40, "Title", 1 }, { 190, "Length", 4 }, { 258, "Rating", -1 }, { 350, "Artist", 2 }, { 462, "Album", 3 } };
    for (int i = 0; i < 6; i++) {
        gfx_text(x0 + cols[i].x, cy + HDR_Y + 6, cols[i].name, 0xC8DAF0, -1);
        if (cols[i].sort > 0 && cols[i].sort == g_sort) gfx_char(x0 + cols[i].x + gfx_text_width(cols[i].name) + 6, cy + HDR_Y + 6, 31, 0xC8DAF0, -1);
    }
    gfx_clip(x0, cy + ROW0, LIST_W, ROWS * ROW_H);
    int playing = audio_track();
    for (int r = 0; r < ROWS; r++) {
        int i = g_scroll + r;
        int y = cy + ROW0 + r * ROW_H;
        gfx_fill(x0, y, LIST_W, ROW_H, (r & 1) ? COL_ROW_B : COL_ROW_A);
        if (i >= g_nview) continue;
        int t = g_view[i];
        const MediaEntry* e = media_entry(t);
        bool sel = (i == g_sel), isp = (t == playing);
        if (sel) {
            gfx_blend_gv(x0 + 2, y + 1, LIST_W - 4, ROW_H - 2, 0x3A74B8, 0x1B4678, 255, 255, 2, 2);
            gfx_rect(x0 + 2, y + 1, LIST_W - 4, ROW_H - 2, 0x78B4F0);
        }
        unsigned fg = (sel || isp) ? 0xFFFFFF : COL_TEXT;
        if (isp) { if (audio_paused()) glyph_bars(x0 + 14, y + 15, 10, COL_ACCENT); else glyph_play(x0 + 14, y + 15, 12, 0x9AD8FF); }
        else { char n[4]; put2(n, (unsigned)(i + 1)); n[2] = 0; gfx_text(x0 + 10, y + 7, n[0] == '0' ? n + 1 : n, COL_DIM, -1); }
        text_clip(x0 + 40, y + 7, e->title, 17, fg, isp);
        char tm[12]; time_str(tm, e->seconds);
        gfx_text(x0 + 190, y + 7, tm, fg, -1);
        stars(x0 + 258, y + 9, e->rating, 16);
        text_clip(x0 + 350, y + 7, e->artist, 13, fg, false);
        text_clip(x0 + 462, y + 7, e->album, 11, fg, false);
    }
    gfx_noclip();
    if (g_nview == 0) {
        gfx_text(x0 + 30, cy + ROW0 + 30, media_count() == 0 ? "No music found on the media disk." : "Nothing matches.", COL_DIM, -1);
        if (media_count() == 0) {
            gfx_text(x0 + 30, cy + ROW0 + 60, "Put .wav files in the media folder, run", COL_DIM, -1);
            gfx_text(x0 + 30, cy + ROW0 + 80, "python tools/pack_media.py and start QEMU", COL_DIM, -1);
            gfx_text(x0 + 30, cy + ROW0 + 100, "with  -drive ...media.img,if=ide,index=2", COL_DIM, -1);
        }
    }
    // scroll bar when the list is longer than the window
    if (g_nview > ROWS) {
        int th = ROWS * ROW_H, bh = th * ROWS / g_nview, by = th * g_scroll / g_nview;
        gfx_fill(x0 + LIST_W - 6, cy + ROW0, 5, th, 0x0A1628);
        gfx_fill(x0 + LIST_W - 6, cy + ROW0 + by, 5, bh, 0x4A7AB0);
    }
}

static void draw_bars(int x, int y_base, int nbars, int bw, int gap, int maxh) {
    for (int b = 0; b < nbars; b++) {
        int v = g_lv[b * 16 / nbars];
        int h = 6 + v * (maxh - 6) / 255;
        int bx = x + b * (bw + gap);
        gfx_gradient_v(bx, y_base - h, bw, h, 0xE4F6FF, 0x2F78D0);
        gfx_blend(bx - 2, y_base - h - 2, bw + 4, h + 4, 0x6AB8FF, 28);        // soft glow
        gfx_fill(bx, y_base - h, bw, 2, 0xFFFFFF);
    }
}

static void draw_viz(int cx, int cy) {
    int x0 = cx + LIST_X, y0 = cy + VIZ_Y;
    gfx_hline(x0, y0, LIST_W, 0x050E1C);
    gfx_gradient_v(x0, y0 + 1, LIST_W, TRANS_Y - VIZ_Y - 1, 0x0A1830, 0x123C70);
    draw_bars(x0 + (LIST_W - 16 * 22 + 8) / 2, cy + TRANS_Y - 14, 16, 14, 8, 118);
}

static void draw_viz_video(int cx, int cy) {
    int x0 = cx + LIST_X, y0 = cy + VIZ_Y;
    gfx_hline(x0, y0, LIST_W, 0x050E1C);
    gfx_gradient_v(x0, y0 + 1, LIST_W, TRANS_Y - VIZ_Y - 1, 0x0A1830, 0x123C70);
    const char* a = media_count() ? "Click a video to play it" : "No videos on the media disk";
    gfx_text(x0 + (LIST_W - gfx_text_width(a)) / 2, y0 + 56, a, COL_TEXT, -1);
    const char* b = "Left / Right arrows jump 10 seconds while a video plays";
    gfx_text(x0 + (LIST_W - gfx_text_width(b)) / 2, y0 + 84, b, COL_DIM, -1);
}

static void draw_panel(int cx, int cy) {
    int x0 = cx + PANEL_X;
    gfx_fill(x0, cy + NAV_H, CW - PANEL_X, TRANS_Y - NAV_H, COL_BODY);
    gfx_vline(x0, cy + NAV_H, TRANS_Y - NAV_H, 0x050E1C);
    gfx_text_bold(x0 + 12, cy + 58, "Now Playing", 0xFFFFFF, -1);
    int t = current_info_track();
    const MediaEntry* e = media_entry(t);
    if (!e) { gfx_text(x0 + 12, cy + 100, "Nothing selected", COL_DIM, -1); return; }
    VideoInfo* vi = 0;
    if (e->kind == 1) {
        if (g_thumb_track != t) {                                     // decode a preview picture once per video
            g_thumb_track = t;
            if (video_info(t, &g_thumb_vi)) { int tw, th; video_decode(t, g_thumb_vi.frames / 3, vthumb, VID_MAX_W, &tw, &th); }
            else g_thumb_track = -2;
        }
        gfx_fill(x0 + 12, cy + 84, 191, 186, 0x050A14);
        if (g_thumb_track == t) {
            int dw = 191, dh = 191 * g_thumb_vi.h / g_thumb_vi.w;
            gfx_blit_scaled(x0 + 12, cy + 84 + (186 - dh) / 2, dw, dh, vthumb, g_thumb_vi.w, g_thumb_vi.h, VID_MAX_W);
            vi = &g_thumb_vi;
        }
        gfx_rect(x0 + 12, cy + 84, 191, 186, 0xA8D8F0);
    } else album_art(x0 + 12, cy + 84, 191, 186, e->album, 8);
    text_clip(x0 + 12, cy + 284, e->title, 26, 0xFFFFFF, true);
    text_clip(x0 + 12, cy + 304, e->artist, 26, COL_TEXT, false);
    char line1[40]; int n = 0;
    for (int i = 0; e->album[i] && n < 22; i++) line1[n++] = e->album[i];
    if (e->year) { line1[n++] = ' '; line1[n++] = 0x07; line1[n++] = ' '; unsigned yv = e->year; line1[n++] = (char)('0' + yv / 1000 % 10); line1[n++] = (char)('0' + yv / 100 % 10); line1[n++] = (char)('0' + yv / 10 % 10); line1[n++] = (char)('0' + yv % 10); }
    line1[n] = 0;
    gfx_text(x0 + 12, cy + 322, line1, COL_TEXT, -1);
    stars(x0 + 12, cy + 346, e->rating, 15);
    char info[40]; n = 0;
    unsigned khz10 = e->rate / 100;                        // 441 = 44.1 kHz
    if (khz10 >= 100) info[n++] = (char)('0' + khz10 / 100);
    info[n++] = (char)('0' + (khz10 / 10) % 10); info[n++] = '.'; info[n++] = (char)('0' + khz10 % 10);
    const char* tail = e->chans == 2 ? " kHz - Stereo - WAV" : " kHz - Mono - WAV";
    if (vi) {                                                          // video: "480x270 - 15 fps - Video"
        n = 0;
        int dims[3] = { vi->w, vi->h, vi->fps };
        for (int k = 0; k < 3; k++) {
            char tmp[8]; int tn = 0; int v = dims[k];
            if (v == 0) tmp[tn++] = '0';
            while (v > 0) { tmp[tn++] = (char)('0' + v % 10); v /= 10; }
            while (tn > 0) info[n++] = tmp[--tn];
            if (k == 0) info[n++] = 'x';
            if (k == 1) { const char* u = " - "; for (int i = 0; u[i]; i++) info[n++] = u[i]; }
        }
        const char* u = " fps"; for (int i = 0; u[i]; i++) info[n++] = u[i];
    } else for (int i = 0; tail[i]; i++) info[n++] = tail[i];
    info[n] = 0;
    gfx_text(x0 + 12, cy + 370, info, COL_DIM, -1);
}

static void draw_video(int cx, int cy) {
    int areaw = CW, areah = TRANS_Y - NAV_H - 0;
    gfx_fill(cx, cy + NAV_H, areaw, areah, 0x000000);
    if (g_vshown < 0 || g_vi.w <= 0) { gfx_text(cx + areaw / 2 - 40, cy + NAV_H + areah / 2 - 8, "Loading...", 0xA0B8D8, -1); return; }
    int dw = areaw, dh = areaw * g_vi.h / g_vi.w;
    if (dh > areah) { dh = areah; dw = areah * g_vi.w / g_vi.h; }
    gfx_blit_scaled(cx + (areaw - dw) / 2, cy + NAV_H + (areah - dh) / 2, dw, dh, vframe, g_vi.w, g_vi.h, VID_MAX_W);
}

static void draw_now_playing(int cx, int cy) {
    gfx_fill(cx, cy + NAV_H, CW, TRANS_Y - NAV_H, COL_BODY);
    gfx_gradient_v(cx, cy + NAV_H, CW, TRANS_Y - NAV_H, 0x0B1A30, 0x10305C);
    int t = current_info_track();
    const MediaEntry* e = media_entry(t);
    if (!e) { gfx_text(cx + 60, cy + 100, "Nothing to play. Choose a song in the Library.", COL_DIM, -1); return; }
    if (e->kind == 1) { draw_video(cx, cy); return; }
    album_art(cx + 60, cy + 84, 310, 310, e->album, 13);
    int tx = cx + 410;
    // big title: two pixel-doubled lines would not fit long names, so shrink to scale 2 only for short titles
    int len = 0; while (e->title[len]) len++;
    if (len <= 22) for (int i = 0; i < len; i++) gfx_char_scaled(tx + i * 16, cy + 90, (unsigned char)e->title[i], 0xFFFFFF, 2);
    else gfx_text_bold(tx, cy + 96, e->title, 0xFFFFFF, -1);
    gfx_text_bold(tx, cy + 138, e->artist, COL_TEXT, -1);
    gfx_text(tx, cy + 162, e->album, COL_DIM, -1);
    stars(tx, cy + 190, e->rating, 16);
    draw_bars(tx, cy + 480, 16, 22, 10, 220);
}

static void draw_placeholder(int cx, int cy, const char* a, const char* b) {
    gfx_fill(cx + SB_W, cy + NAV_H, CW - SB_W, TRANS_Y - NAV_H, COL_BODY);
    int w1 = gfx_text_width(a), w2 = gfx_text_width(b);
    int mx = cx + SB_W + (CW - SB_W) / 2;
    gfx_text_bold(mx - w1 / 2, cy + 230, a, 0xFFFFFF, -1);
    gfx_text(mx - w2 / 2, cy + 260, b, COL_DIM, -1);
}

// transport geometry
#define SEEK_X 20
#define SEEK_W 900
#define SEEK_Y 541
#define BTN_Y 580
static const int btn_x[6] = { 347, 388, 431, 476, 532, 586 };    // shuffle, repeat, stop, prev, play, next
#define VOL_X 827
#define VOL_W 90

static void draw_transport(int cx, int cy) {
    int y0 = cy + TRANS_Y;
    gfx_gradient_v(cx, y0, CW, CH - TRANS_Y, 0x12305A, 0x07142A);
    gfx_hline(cx, y0, CW, 0x050E1C);
    gfx_hline(cx, y0 + 1, CW, 0x2A5488);
    // seek bar
    unsigned tot = audio_total_seconds();
    unsigned ms = audio_millis();
    int sx = cx + SEEK_X, sy = cy + SEEK_Y;
    gfx_fill(sx, sy - 3, SEEK_W, 6, 0x08101E);
    gfx_rect(sx - 1, sy - 4, SEEK_W + 2, 8, 0x3A5C88);
    int kx = sx;
    if (audio_playing() && tot) {
        unsigned total_ms = tot * 1000;
        unsigned show_ms = ms;
        if (g_drag == 1) { int dx = g_drag_x - SEEK_X; if (dx < 0) dx = 0; if (dx > SEEK_W) dx = SEEK_W; show_ms = (unsigned)dx * (total_ms / SEEK_W); }
        int fw = (int)(show_ms / (total_ms / SEEK_W + 1));
        if (fw > SEEK_W) fw = SEEK_W;
        gfx_gradient_v(sx, sy - 3, fw, 6, 0x8CD8FF, 0x2C84E0);
        kx = sx + fw;
        disc(kx, sy, 7, 0xF4FAFF, 0x8CB8E8);
        ring(kx, sy, 7, 0x2A5A98);
        char tm[12]; int n = time_str(tm, show_ms / 1000);
        int tw = n * 8 + 12;
        gfx_blend_gv(kx - tw / 2, y0 - 12, tw, 19, 0xF4F8FC, 0xC8D8EC, 255, 255, 3, 3);
        gfx_rect(kx - tw / 2, y0 - 12, tw, 19, 0x5A7AA0);
        gfx_text(kx - tw / 2 + 6, y0 - 11, tm, 0x10202F, -1);
    } else {
        disc(sx, sy, 7, 0x8CA0BC, 0x506A8C); ring(sx, sy, 7, 0x2A4A78);
    }
    // time + title
    char a[12], b[12], tl[28]; int n = 0;
    time_str(a, ms / 1000); time_str(b, tot);
    for (int i = 0; a[i]; i++) tl[n++] = a[i];
    tl[n++] = ' '; tl[n++] = '/'; tl[n++] = ' ';
    for (int i = 0; b[i]; i++) tl[n++] = b[i];
    tl[n] = 0;
    gfx_text(cx + 20, cy + 556, tl, COL_TEXT, -1);
    int tr = audio_track();
    if (g_msg == AUDIO_NO_CARD) text_clip(cx + 20, cy + 576, "No sound card: add -device sb16,audiodev=snd0", 34, 0xFFB0A0, false);
    else if (g_msg == AUDIO_BAD_FILE) text_clip(cx + 20, cy + 576, "This file cannot be played", 34, 0xFFB0A0, false);
    else if (tr >= 0) text_clip(cx + 20, cy + 576, media_name(tr), 34, COL_DIM, false);
    // buttons
    int by = cy + BTN_Y;
    round_btn(cx + btn_x[0], by, 16, g_shuffle); glyph_shuffle(cx + btn_x[0], by, g_shuffle ? 0xA8E8FF : 0xE8F2FF);
    round_btn(cx + btn_x[1], by, 16, g_repeat);  glyph_repeat(cx + btn_x[1], by, g_repeat ? 0xA8E8FF : 0xE8F2FF);
    round_btn(cx + btn_x[2], by, 16, false);     glyph_stop(cx + btn_x[2], by, 10, 0xFFFFFF);
    round_btn(cx + btn_x[3], by, 16, false);     glyph_prev(cx + btn_x[3], by, 12, 0xFFFFFF);
    // big play/pause button: white ring, dark centre, glow
    gfx_blend(cx + btn_x[4] - 34, by - 34, 68, 68, 0x4AA8F8, 18);
    disc(cx + btn_x[4], by, 28, 0x20406C, 0x081830);
    ring(cx + btn_x[4], by, 28, 0xFFFFFF); ring(cx + btn_x[4], by, 27, 0xFFFFFF);
    if (audio_playing() && !audio_paused()) glyph_bars(cx + btn_x[4], by, 22, 0xFFFFFF); else glyph_play(cx + btn_x[4] + 2, by, 24, 0xFFFFFF);
    round_btn(cx + btn_x[5], by, 16, false);     glyph_next(cx + btn_x[5], by, 12, 0xFFFFFF);
    // volume
    glyph_speaker(cx + 806, by + 2, 0xE8F2FF);
    gfx_fill(cx + VOL_X, by - 2, VOL_W, 4, 0x08101E);
    gfx_rect(cx + VOL_X - 1, by - 3, VOL_W + 2, 6, 0x3A5C88);
    int vw = audio_volume() * VOL_W / 15;
    gfx_gradient_v(cx + VOL_X, by - 2, vw, 4, 0x8CD8FF, 0x2C84E0);
    disc(cx + VOL_X + vw, by, 5, 0xF4FAFF, 0x8CB8E8);
}

static void media_draw(GWin* w, int cx, int cy) {
    (void)w;
    g_cx = cx; g_cy = cy;
    gfx_fill(cx, cy, CW, CH, COL_BODY);
    if (g_tab == TAB_NOW) {
        draw_now_playing(cx, cy);
    } else if (g_tab == TAB_LIB || g_tab == TAB_PLAY) {
        draw_sidebar(cx, cy); draw_table(cx, cy); draw_viz(cx, cy); draw_panel(cx, cy);
    } else if (g_tab == TAB_VIDEO) {
        draw_sidebar(cx, cy); draw_table(cx, cy); draw_viz_video(cx, cy); draw_panel(cx, cy);
    } else {
        draw_sidebar(cx, cy);
        draw_placeholder(cx, cy, "No pictures yet", "Pictures will show up here in a later update.");
    }
    draw_nav(cx, cy);
    draw_transport(cx, cy);
}

// ---------------- actions ----------------
static void set_tab(int t);
static void set_tab_now() { set_tab(TAB_NOW); }
static void play_track(int t) {
    int r = audio_play(t);
    g_msg = r;
    g_auto = (r == AUDIO_OK);
    const MediaEntry* e = media_entry(t);
    g_pkind = (e && e->kind == 1) ? 1 : 0;
    g_vshown = -1;
    if (r == AUDIO_OK && g_pkind == 1) {
        if (video_info(t, &g_vi)) set_tab_now();
        else { audio_stop(); g_auto = false; g_msg = AUDIO_BAD_FILE; }
    }
}
static void select_row(int i) {
    if (i < 0 || i >= g_nview) return;
    g_sel = i;
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + ROWS) g_scroll = g_sel - ROWS + 1;
}
static void play_row(int i) { select_row(i); if (g_nview) play_track(g_view[g_sel]); }

static int row_of_track(int t) { for (int i = 0; i < g_nview; i++) if (g_view[i] == t) return i; return -1; }

static void step_track(int d) {                  // next / previous in the order of the table
    if (g_nview == 0) return;
    int cur = row_of_track(audio_track());
    if (cur < 0) cur = g_sel;
    int nx;
    if (g_shuffle && g_nview > 1) {
        g_rng = g_rng * 1664525u + 1013904223u + ticks;
        nx = (cur + 1 + (int)((g_rng >> 16) % (unsigned)(g_nview - 1))) % g_nview;
    } else nx = (cur + d + g_nview) % g_nview;
    select_row(nx);
    play_track(g_view[nx]);
}

static void toggle_play() {
    if (audio_playing()) audio_pause(!audio_paused());
    else if (g_nview) play_track(g_view[g_sel]);
}

static void set_tab(int t) {
    g_tab = t;
    if (t == TAB_LIB || t == TAB_PLAY || t == TAB_VIDEO) {
        int k = (t == TAB_VIDEO) ? 1 : 0;
        if (k != g_vkind) { g_vkind = k; g_pl = -1; g_sort = 0; g_scroll = 0; g_sel = 0; rebuild_view(); }
        if (t == TAB_PLAY && g_pl < 0 && media_playlist_count() > 0) { g_pl = 0; rebuild_view(); }
    }
}

static void seek_to_x(int x) {
    unsigned tot = audio_total_seconds();
    if (!audio_playing() || !tot) return;
    int dx = x - SEEK_X; if (dx < 0) dx = 0; if (dx > SEEK_W) dx = SEEK_W;
    unsigned sec = (unsigned)dx * tot / SEEK_W;
    audio_seek(sec);
}
static void set_volume_x(int x) {
    int v = (x - VOL_X) * 15 / VOL_W;
    if (x - VOL_X > VOL_W - 4) v = 15;
    audio_set_volume(v < 0 ? 0 : v);
}
static int dist2(int x, int y, int cx, int cy) { return (x - cx) * (x - cx) + (y - cy) * (y - cy); }

static char g_req[48];                                  // file the Files app asked to play (picked up when the window opens)
static void play_request() {
    if (!g_req[0]) return;
    int t = -1;
    for (int pass = 0; pass < 2 && t < 0; pass++) {
        if (pass == 1) { audio_stop(); g_auto = false; media_init(); rebuild_view(); }      // not found: rescan the drive (a new file may have been copied)
        for (int i = 0; i < media_count(); i++) {
            const char* a = media_file(i); const char* b = g_req; bool same = true;
            while (*a || *b) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x = (char)(x + 32); if (y >= 'A' && y <= 'Z') y = (char)(y + 32); if (x != y) { same = false; break; } a++; b++; }
            if (same) { t = i; break; }
        }
    }
    g_req[0] = 0;
    if (t < 0) { g_msg = AUDIO_BAD_FILE; return; }
    const MediaEntry* e = media_entry(t);
    g_vkind = (e && e->kind == 1) ? 1 : 0;
    rebuild_view();
    int r = row_of_track(t);
    if (r >= 0) select_row(r);
    play_track(t);
}
static void request_impl(const char* name) {           // play this file (opens/refreshes the player)
    int i = 0; for (; name[i] && i < 47; i++) g_req[i] = name[i]; g_req[i] = 0;
    if (g_open) { play_request(); gwin_damage_all(); }
}
#ifdef UAPP_BUILD
void ua_app_open(const char* name) { request_impl(name); }            // the kernel hands over a file name (from the Files app)
#else
bool r3_media_request(const char* name);                               // gapp_r3_apps.cpp: true when the ring 3 player takes the file
void media_request_file(const char* name) { if (!r3_media_request(name)) request_impl(name); }
#endif
static void media_init_win(GWin* w) {
    (void)w;
#ifdef UAPP_BUILD
    if (!vframe) { vframe = (unsigned int*)kmalloc(VID_MAX_W * VID_MAX_H * 4); vthumb = (unsigned int*)kmalloc(VID_MAX_W * VID_MAX_H * 4); }
#endif
    media_init();
    g_open = true; g_tab = TAB_LIB; g_vkind = 0; g_vshown = -1; g_thumb_track = -1; g_pkind = 0; g_sort = 0; g_pl = -1; g_slen = 0; g_search[0] = 0; g_sfocus = false;
    g_sel = 0; g_scroll = 0; g_drag = 0; g_msg = 0; g_auto = false;
    for (int i = 0; i < 16; i++) g_lv[i] = 0;
    rebuild_view();
    play_request();
}

static bool media_click(GWin* w, int x, int y) {
    (void)w;
    bool was_focus = g_sfocus;
    g_sfocus = false;
    // nav bar
    if (y < NAV_H) {
        if (x >= 760 && x < 920 && y >= 9 && y < 35) { g_sfocus = true; return true; }
        if (dist2(x, y, 28, 22) < 144) { set_tab(g_tab > 0 ? g_tab - 1 : 0); return true; }
        if (dist2(x, y, 56, 22) < 144) { set_tab(g_tab < 4 ? g_tab + 1 : 4); return true; }
        for (int i = 0; i < 5; i++) if (x >= tab_x(i) - 6 && x < tab_x(i) + gfx_text_width(tab_name[i]) + 10) { set_tab(i); return true; }
        return was_focus;
    }
    // transport bar
    if (y >= TRANS_Y) {
        if (y >= SEEK_Y - 9 && y <= SEEK_Y + 9 && x >= SEEK_X - 8 && x <= SEEK_X + SEEK_W + 8) {
            if (audio_playing()) { g_drag = 1; g_drag_x = x; }
            return true;
        }
        if (dist2(x, y, btn_x[0], BTN_Y) < 18 * 18) { g_shuffle = !g_shuffle; return true; }
        if (dist2(x, y, btn_x[1], BTN_Y) < 18 * 18) { g_repeat = !g_repeat; return true; }
        if (dist2(x, y, btn_x[2], BTN_Y) < 18 * 18) { audio_stop(); g_auto = false; g_msg = 0; return true; }
        if (dist2(x, y, btn_x[3], BTN_Y) < 18 * 18) { step_track(-1); return true; }
        if (dist2(x, y, btn_x[4], BTN_Y) < 30 * 30) { toggle_play(); return true; }
        if (dist2(x, y, btn_x[5], BTN_Y) < 18 * 18) { step_track(1); return true; }
        if (x >= VOL_X - 8 && x <= VOL_X + VOL_W + 8 && y >= BTN_Y - 12 && y <= BTN_Y + 12) { g_drag = 2; g_drag_x = x; set_volume_x(x); return true; }
        return was_focus;
    }
    if (g_tab == TAB_NOW) return was_focus;
    // sidebar
    if (x < SB_W) {
        if (y >= 78 && y < 106) { set_tab(TAB_LIB); g_pl = -1; rebuild_view(); return true; }
        if (y >= 106 && y < 132) { set_tab(TAB_VIDEO); return true; }
        if (y >= 132 && y < 236) {
            int i = (y - 132) / 26; if (i > 2) i = 2;
            if (g_tab == TAB_VIDEO) return true;                       // (these links sort music)
            set_tab(TAB_LIB); g_pl = -1; g_sort = (i == 0) ? 1 : i + 1; rebuild_view(); return true;
        }
        if (y >= 252) {
            int i = (y - 252) / 26;
            if (i < media_playlist_count() && g_tab != TAB_VIDEO) { set_tab(TAB_PLAY); g_pl = i; rebuild_view(); return true; }
        }
        return was_focus;
    }
    if (g_tab != TAB_LIB && g_tab != TAB_PLAY && g_tab != TAB_VIDEO) return was_focus;
    // table header: click a column title to sort
    if (x >= LIST_X && x < LIST_X + LIST_W && y >= HDR_Y && y < HDR_Y + HDR_H) {
        int rx = x - LIST_X;
        int s = rx >= 462 ? 3 : rx >= 350 ? 2 : (rx >= 258 && rx < 350) ? 0 : rx >= 190 ? 4 : rx >= 40 ? 1 : 0;
        if (rx >= 258 && rx < 350) return was_focus;
        g_sort = (g_sort == s && s != 0) ? 0 : s;
        rebuild_view();
        return true;
    }
    // table rows: click = play
    if (x >= LIST_X && x < LIST_X + LIST_W && y >= ROW0 && y < ROW0 + ROWS * ROW_H) {
        int i = g_scroll + (y - ROW0) / ROW_H;
        if (i < g_nview) play_row(i);
        return true;
    }
    return was_focus;
}

static bool media_move(GWin* w, int x, int y, bool left_down) {
    (void)w; (void)y;
    if (!left_down) { g_drag = 0; return false; }
    if (g_drag == 1) { g_drag_x = x; return true; }
    if (g_drag == 2) { set_volume_x(x); return true; }
    return false;
}
static bool media_release(GWin* w, int x, int y) {
    (void)w; (void)y;
    if (g_drag == 1) { seek_to_x(x); g_drag = 0; return true; }
    if (g_drag == 2) { g_drag = 0; return true; }
    return false;
}

static bool media_key(GWin* w, int key) {
    (void)w;
    if (g_sfocus) {
        if (key == 27) { g_slen = 0; g_search[0] = 0; g_sfocus = false; rebuild_view(); return true; }
        if (key == '\n' || key == 13) { g_sfocus = false; return true; }
        if (key == 8) { if (g_slen > 0) { g_search[--g_slen] = 0; rebuild_view(); } return true; }
        if (key >= 32 && key < 127 && g_slen < 20) { g_search[g_slen++] = (char)key; g_search[g_slen] = 0; rebuild_view(); return true; }
        return true;
    }
    if (key == ' ') { toggle_play(); return true; }
    if (key == '\n' || key == 13) { play_row(g_sel); return true; }
    if (key == 1) { select_row(g_sel - 1); return true; }
    if (key == 2) { select_row(g_sel + 1); return true; }
    if (key == 27 && g_tab == TAB_NOW && g_pkind == 1) { set_tab(TAB_VIDEO); return true; }          // leave the video (it keeps playing)
    if ((key == 3 || key == 4) && audio_playing() && g_pkind == 1) {                       // left/right: jump 10 seconds
        int sec = (int)audio_seconds() + (key == 4 ? 10 : -10);
        audio_seek(sec < 0 ? 0 : (unsigned)sec);
        return true;
    }
    if (key == 3) { audio_set_volume(audio_volume() - 1); return true; }
    if (key == 4) { audio_set_volume(audio_volume() + 1); return true; }
    if (key == 's') { audio_stop(); g_auto = false; return true; }
    if (key == 'n') { step_track(1); return true; }
    if (key == 'p') { step_track(-1); return true; }
    if (key == 'h') { g_shuffle = !g_shuffle; return true; }
    if (key == 'r') { g_repeat = !g_repeat; return true; }
    if (key == '/') { g_sfocus = true; return true; }
    return false;
}

static void song_ended() {                       // a song finished by itself: go on, or stop
    const MediaEntry* first = g_nview ? media_entry(g_view[0]) : 0;
    if (!first || (first->kind == 1) != (g_pkind == 1)) { g_auto = false; return; }     // the table lists the other kind: do not wander off
    int cur_row = g_sel;
    if (g_repeat || g_shuffle || cur_row + 1 < g_nview) step_track(1);
    else { g_auto = false; if (g_pkind == 1) set_tab(TAB_VIDEO); }      // last video finished: back to the video list
}

void media_fast();
#ifdef UAPP_BUILD
static bool media_tick(GWin* w) { (void)w; bool a = g_auto; media_fast(); return audio_playing() || a; }     // in the box the kernel's 50 ms timer arrives as a tick event
#else
static bool media_tick(GWin* w) { (void)w; return audio_playing(); }
#endif
static void media_close(GWin* w) { (void)w; audio_stop(); g_open = false; g_auto = false; }

// Called by the desktop about every 50 ms while music plays: animates the visualizer and seek bar, moves on to the next song.
#ifndef UAPP_BUILD
bool r3_media_fast();                                               // gapp_r3_apps.cpp: true when the ring 3 player handled this timer call
#endif
void media_fast() {
#ifndef UAPP_BUILD
    if (r3_media_fast()) return;
#endif
    if (!g_open) return;
    if (g_auto && !audio_playing()) { song_ended(); gwin_damage_rect(g_cx, g_cy, CW, CH); return; }
    if (!audio_playing()) return;
    { static unsigned int last_t = 0; if (ticks - last_t < 5) return; last_t = ticks; }   // the shell calls this after EVERY mouse move: animate at most 20 times a second so a slow PC is not swamped
    if (g_pkind == 1 && g_vi.fps > 0) {                              // video: show the picture that belongs to the audio clock
        unsigned int want = audio_millis() * (unsigned)g_vi.fps / 1000;
        if (want >= g_vi.frames) want = g_vi.frames - 1;
        if ((int)want != g_vshown) {
            int w, h;
            if (video_decode(audio_track(), want, vframe, VID_MAX_W, &w, &h)) { g_vi.w = w; g_vi.h = h; }
            g_vshown = (int)want;
            if (g_tab == TAB_NOW) gwin_damage_rect(g_cx, g_cy + NAV_H, CW, TRANS_Y - NAV_H);
        }
    }
    static int phase = 0;
    phase ^= 1;
    unsigned char now[16];
    audio_levels(now);
    for (int b = 0; b < 16; b++) {
        int v = g_lv[b];
        if (now[b] >= v) v = now[b]; else { v -= 14 + v / 8; if (v < now[b]) v = now[b]; }
        g_lv[b] = (unsigned char)(v < 0 ? 0 : v);
    }
    if (phase) return;                           // repaint every second call (about 10 times a second)
    if (g_tab == TAB_NOW) { if (g_pkind == 0) gwin_damage_rect(g_cx, g_cy + NAV_H, CW, CH - NAV_H); }
    else gwin_damage_rect(g_cx + LIST_X, g_cy + VIZ_Y, LIST_W, TRANS_Y - VIZ_Y);
    gwin_damage_rect(g_cx, g_cy + TRANS_Y - 14, CW, 44);      // seek bar, tooltip and time
}

const GApp gapp_media = {
    "XIE Media Player", 0, CW, CH,
    media_init_win, media_draw, media_click, media_move, media_release, media_key, media_tick, media_close
};
