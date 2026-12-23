// XIE window manager (Windows 2000 look). Implements every gwin_* function from gfx_win.h.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_vista.h"

static const GApp* const apps[GA_COUNT] = { &gapp_calc, &gapp_sysinfo, &gapp_paint, &gapp_mines,
    &gapp_notes, &gapp_files, &gapp_terminal, &gapp_snake, &gapp_settings, &gapp_media, &gapp_explorer,
    &gapp_notepad, &gapp_pictures, &gapp_clock, &gapp_taskmgr, &gapp_control, &gapp_help,
    &gapp_code, &gapp_image, &gapp_video, &gapp_browser, &gapp_assist, &gapp_beats, &gapp_units, &gapp_cal, &gapp_todo, &gapp_pdf, &gapp_netmon };

static GWin wins[GA_COUNT];       // one window slot per app
static bool minimized[GA_COUNT];  // true = hidden by its [_] button
static int zlist[GA_COUNT];       // z-order of open windows (app numbers), front = last
static int zn = 0;
static int olist[GA_COUNT];       // open order (taskbar order)
static int on_ = 0;

static bool dragging = false;     // title bar drag in progress
static int drag_app = -1;
static int grab_x = 0, grab_y = 0;
static int capture_app = -1;      // app that got a client click and keeps receiving moves until release

#define BORDER 6
#define TITLE_H 26
#define CLIENT_DY 32              // client top = window y + 32 (glass title bar)
#define FRAME_W 12                // left+right border
#define FRAME_H 38                // top (32) + bottom border (6)
// glass caption buttons (Vista style, hang from the top edge): [ _ ][ [] ][ X ]
#define CAP_H 20
#define CAP_MIN_W 28
#define CAP_MAX_W 28
#define CAP_CLOSE_W 48
#define TASKBAR_Y (GFX_HT - 40)
#define WA_B (gfx_dark ? GFX_HT : TASKBAR_Y)       // work area: bottom edge (Dark Pro has no bottom bar)
#define WA_T (gfx_dark ? 40 : 0)                    // top edge (the Dark Pro status bar)
#define WA_L (gfx_dark ? 60 : 0)                    // left edge (the Dark Pro dock)
#define SHADOW 9                  // soft drop shadow around every window (pixels)

// ---- damage rectangles ----
// Whenever something on screen changes, the window manager remembers WHICH part of the screen changed (a "dirty
// rectangle") so the desktop can repaint just that part instead of all 800x600 pixels.
// Rectangles are stored as left/top (x0,y0) and right/bottom (x1,y1, exclusive = one past the last pixel).
#define DMG_MAX 6
struct DRect { int x0, y0, x1, y1; };
static DRect dmg[DMG_MAX];
static int dmg_n = 0;

static int drect_area(const DRect& r) { return (r.x1 - r.x0) * (r.y1 - r.y0); }
static DRect drect_union(const DRect& a, const DRect& b) {
    DRect r;
    r.x0 = a.x0 < b.x0 ? a.x0 : b.x0;
    r.y0 = a.y0 < b.y0 ? a.y0 : b.y0;
    r.x1 = a.x1 > b.x1 ? a.x1 : b.x1;
    r.y1 = a.y1 > b.y1 ? a.y1 : b.y1;
    return r;
}

// Add a dirty rectangle (screen coordinates, clamped to the screen). Rectangles that overlap or lie close together
// are merged: we merge when the box around both is not bigger than the two together.
void gwin_damage_rect(int x, int y, int w, int h) {
    DRect r;
    r.x0 = x; r.y0 = y; r.x1 = x + w; r.y1 = y + h;
    if (r.x0 < 0) r.x0 = 0;
    if (r.y0 < 0) r.y0 = 0;
    if (r.x1 > GFX_W) r.x1 = GFX_W;
    if (r.y1 > GFX_HT) r.y1 = GFX_HT;
    if (r.x0 >= r.x1 || r.y0 >= r.y1) return;
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < dmg_n; i++) {
            DRect u = drect_union(dmg[i], r);
            if (drect_area(u) <= drect_area(dmg[i]) + drect_area(r)) {
                r = u;
                dmg[i] = dmg[dmg_n - 1];     // remove entry i (move the last one into its place)
                dmg_n--;
                merged = true;
                break;
            }
        }
    }
    if (dmg_n == DMG_MAX) {                  // list full: collapse everything into one big box
        for (int i = 0; i < dmg_n; i++) r = drect_union(r, dmg[i]);
        dmg_n = 0;
    }
    dmg[dmg_n++] = r;
}
void gwin_damage_all() { dmg_n = 0; gwin_damage_rect(0, 0, GFX_W, GFX_HT); }
bool gwin_has_damage() { return dmg_n > 0; }
// Hand out one dirty rectangle (and forget it). Call in a loop until it returns false.
bool gwin_take_damage(int* x, int* y, int* w, int* h) {
    if (dmg_n == 0) return false;
    DRect r = dmg[--dmg_n];
    *x = r.x0; *y = r.y0; *w = r.x1 - r.x0; *h = r.y1 - r.y0;
    return true;
}

// ---- list helpers ----
static void list_remove(int* list, int& n, int app) {
    int j = 0;
    for (int i = 0; i < n; i++) {
        if (list[i] != app) { list[j] = list[i]; j++; }
    }
    n = j;
}

static void raise_win(int app) {
    list_remove(zlist, zn, app);
    zlist[zn] = app;
    zn++;
}

// topmost visible (not minimized) window, or -1
static int front_app() {
    for (int i = zn - 1; i >= 0; i--) {
        if (!minimized[zlist[i]]) return zlist[i];
    }
    return -1;
}

// damage helpers for one window
static void dmg_win(int a) { GWin* w = &wins[a]; gwin_damage_rect(w->x - SHADOW, w->y - SHADOW, w->w + 2 * SHADOW, w->h + 2 * SHADOW + 3); }   // (the shadow sticks out)
static void dmg_client(int a) { GWin* w = &wins[a]; gwin_damage_rect(w->x + BORDER, w->y + CLIENT_DY, wins[a].cw, wins[a].ch); }
static void dmg_title(int a) { GWin* w = &wins[a]; gwin_damage_rect(w->x, w->y, w->w, CLIENT_DY); }
static void dmg_taskbar() { gwin_damage_rect(0, TASKBAR_Y, GFX_W, GFX_HT - TASKBAR_Y); }
// After anything that may change which window is in front: the old and new front windows change their title colour,
// and the taskbar buttons change.
static void front_changed(int old_front) {
    int nf = front_app();
    if (nf == old_front) return;
    if (old_front >= 0 && wins[old_front].open && !minimized[old_front]) dmg_title(old_front);
    if (nf >= 0) dmg_title(nf);
    dmg_taskbar();
}

static bool inside(int px, int py, int x, int y, int w, int h) {
    return px >= x && py >= y && px < x + w && py < y + h;
}

// topmost visible window under the point, or -1
static int app_at_point(int mx, int my) {
    for (int i = zn - 1; i >= 0; i--) {
        int a = zlist[i];
        if (minimized[a]) continue;
        GWin* w = &wins[a];
        if (inside(mx, my, w->x, w->y, w->w, w->h)) return a;
    }
    return -1;
}

// ---- title bar buttons ----
static void btn_close_pos(GWin* w, int& bx, int& by) { bx = w->x + w->w - 8 - CAP_CLOSE_W; by = w->y + 1; }
static void btn_max_pos(GWin* w, int& bx, int& by)   { bx = w->x + w->w - 8 - CAP_CLOSE_W - CAP_MAX_W + 1; by = w->y + 1; }
static void btn_min_pos(GWin* w, int& bx, int& by)   { bx = w->x + w->w - 8 - CAP_CLOSE_W - CAP_MAX_W - CAP_MIN_W + 2; by = w->y + 1; }

const char* gwin_title(int app) { return apps[app]->title; }
const VIcon* gwin_icon(int app) {
    switch (app) {
    case GA_CALC: return &vicon_calc;
    case GA_NETMON: return &vicon_taskmgr;
    case GA_SYSINFO: return &vicon_computer;
    case GA_PAINT: return &vicon_paint;
    case GA_MINES: return &vicon_mines;
    case GA_NOTES: return &vicon_notes;
    case GA_FILES: case GA_EXPLORER: return &vicon_files;
    case GA_TERMINAL: return &vicon_terminal;
    case GA_SNAKE: return &vicon_snake;
    case GA_MEDIA: return &vicon_media;
    case GA_NOTEPAD: return &vicon_notes;
    case GA_PICTURES: return &vicon_pictures;
    case GA_CLOCK: return &vicon_clock;
    case GA_TASKMGR: return &vicon_taskmgr;
    case GA_CONTROL: return &vicon_settings;
    case GA_HELP: return &vicon_help;
    case GA_CODE: return &vicon_notes;        // (placeholder icons until the real ones are drawn)
    case GA_IMAGE: return &vicon_paint;
    case GA_VIDEO: return &vicon_media;
    case GA_BROWSER: return &vicon_computer;
    case GA_ASSIST: return &vicon_help;
    case GA_BEATS: return &vicon_media;
    case GA_UNITS: return &vicon_calc;
    case GA_CAL: return &vicon_clock;
    case GA_TODO: return &vicon_notes;
    case GA_PDF: return &vicon_files;
    default: return &vicon_settings;
    }
}

static int hov_app = -1, hov_btn = -1;        // caption button under the mouse: window, 0 min / 1 max / 2 close

// one glossy caption button. kind: 0 minimize, 1 maximize (disabled), 2 close
static void draw_cap(int bx, int by, int bw, int kind, bool active, bool hot) {
    unsigned int top, bot, glow;
    if (kind == 2) { top = 0xE9917D; bot = 0xC23418; glow = 0xFF7A50; }
    else           { top = 0xA9C8E6; bot = 0x3F6FA3; glow = 0x7FC4FF; }
    if (!active) { top = gfx_mix(top, 0xB8C4D0, 140); bot = gfx_mix(bot, 0x8090A4, 140); }
    gfx_blend_gv(bx, by, bw, CAP_H, 0x10202F, 0x10202F, 150, 150, 0, 3);                 // dark outline
    gfx_fill(bx + 1, by + 1, bw - 2, CAP_H - 2, 0x000000);                                  // (solid inside so the gradient is exact)
    gfx_gradient_v(bx + 1, by + 1, bw - 2, CAP_H - 2, top, bot);
    gfx_blend(bx + 1, by + 1, bw - 2, (CAP_H - 2) / 2, 0xFFFFFF, hot ? 60 : 32);            // soft upper highlight
    gfx_blend(bx + 3, by + CAP_H - 6, bw - 6, 4, glow, hot ? 190 : 70);                     // glow along the bottom (stronger on hover)
    if (hot) gfx_blend(bx + 1, by + 1, bw - 2, CAP_H - 2, glow, kind == 2 ? 70 : 45);
    int cx = bx + bw / 2, cy = by + CAP_H / 2;
    if (kind == 0) {
        gfx_fill(cx - 5, cy + 2, 11, 4, 0x0B1B2B);
        gfx_fill(cx - 4, cy + 3, 9, 2, 0xFFFFFF);
    } else if (kind == 1) {
        unsigned int fg = active ? 0xFFFFFF : 0xDDE6EE;
        gfx_rect(cx - 5, cy - 4, 11, 9, 0x0B1B2B);
        gfx_rect(cx - 4, cy - 3, 9, 7, fg);
        gfx_hline(cx - 4, cy - 2, 9, fg);
        gfx_hline(cx - 4, cy - 1, 9, fg);
    } else {
        for (int i = -4; i <= 4; i++) {                                                     // thick white X with a dark edge
            for (int t = -1; t <= 2; t++) {
                gfx_pixel(cx + i + t - 0, cy + i, t == -1 || t == 2 ? 0x5A1408 : 0xFFFFFF);
                gfx_pixel(cx - i + t - 0, cy + i, t == -1 || t == 2 ? 0x5A1408 : 0xFFFFFF);
            }
        }
    }
}

static void draw_shadow(GWin* w, bool active) {      // soft shadow: rings of dark getting fainter with distance, slightly lower than the window
    int x = w->x, y = w->y + 3, ww = w->w, hh = w->h;
    for (int d = 1; d <= SHADOW; d++) {
        int k = SHADOW - d + 1;
        int al = k * k * (active ? 80 : 46) / (SHADOW * SHADOW);
        if (al <= 0) continue;
        gfx_blend(x - d, y - d + 3, 1, hh + 2 * d - 6, 0x000000, al);
        gfx_blend(x + ww + d - 1, y - d + 3, 1, hh + 2 * d - 6, 0x000000, al);
        gfx_blend(x - d + 3, y - d, ww + 2 * d - 6, 1, 0x000000, al);
        gfx_blend(x - d + 3, y + hh + d - 1, ww + 2 * d - 6, 1, 0x000000, al);
    }
}

// ---- Dark Pro: flat dark frame with a 1px border, rounded corners and thin silver caption glyphs ----
static const signed char DK_IN[6] = { 5, 3, 2, 1, 1, 0 };           // how far the outline is pulled in on the first rows (rounded corner)
static void dk_px_row(int x, int y, int ww, int r, bool bottom, unsigned int col, int hh) {
    int yy = bottom ? y + hh - 1 - r : y + r;
    int in = DK_IN[r], prev = r == 0 ? -1 : DK_IN[r - 1];
    if (r == 0) { gfx_fill(x + in, yy, ww - 2 * in, 1, col); return; }
    gfx_fill(x + in, yy, prev - in, 1, col);                          // left piece
    gfx_fill(x + ww - prev, yy, prev - in, 1, col);                   // right piece
}
static void draw_frame_dark(GWin* w, bool active) {
    const GApp* a = apps[w->app];
    int x = w->x, y = w->y, ww = w->w, hh = w->h;
    draw_shadow(w, active);
    unsigned int body = active ? 0x12161B : 0x0E1114, edge = active ? 0x47515D : 0x262D35;
    for (int r = 0; r < 5; r++) {                                     // body with rounded corners
        gfx_fill(x + DK_IN[r], y + r, ww - 2 * DK_IN[r], 1, body);
        gfx_fill(x + DK_IN[r], y + hh - 1 - r, ww - 2 * DK_IN[r], 1, body);
    }
    gfx_fill(x, y + 5, ww, hh - 10, body);
    for (int r = 0; r < 6; r++) { dk_px_row(x, y, ww, r, false, edge, hh); dk_px_row(x, y, ww, r, true, edge, hh); }
    gfx_fill(x, y + 5, 1, hh - 10, edge);                              // left and right edge
    gfx_fill(x + ww - 1, y + 5, 1, hh - 10, edge);
    gfx_fill(x + 1, y + CLIENT_DY - 1, ww - 2, 1, 0x232A32);          // line under the title bar
    const VIcon* ic = gwin_icon(w->app);
    gfx_icon(x + 10, y + 8, ic->pal, ic->p16, 16, 16);
    int bx, by;
    btn_min_pos(w, bx, by);
    gfx_clip(x + 32, y + 4, bx - 32 - x - 4 > 0 ? bx - x - 36 : 1, 24);
    gfx_text(x + 34, y + 8, a->title, active ? 0xC8CDD4 : 0x737C87, -1);
    gfx_noclip();
    unsigned int fg = active ? 0xC8CDD4 : 0x6B7480;
    btn_min_pos(w, bx, by);
    if (hov_app == w->app && hov_btn == 0) gfx_fill(bx, by, CAP_MIN_W, CAP_H, 0x1F262D);
    gfx_fill(bx + CAP_MIN_W / 2 - 5, by + 12, 10, 1, fg);
    btn_max_pos(w, bx, by);
    if (hov_app == w->app && hov_btn == 1) gfx_fill(bx, by, CAP_MAX_W, CAP_H, 0x1F262D);
    gfx_rect(bx + CAP_MAX_W / 2 - 4, by + 6, 9, 9, fg);
    gfx_hline(bx + CAP_MAX_W / 2 - 4, by + 7, 9, fg);
    btn_close_pos(w, bx, by);
    bool hc = hov_app == w->app && hov_btn == 2;
    if (hc) gfx_fill(bx, by, CAP_CLOSE_W, CAP_H, 0x7A2B33);
    unsigned int cf = hc ? 0xFFFFFF : fg;
    for (int i = -4; i <= 4; i++) { gfx_pixel(bx + CAP_CLOSE_W / 2 + i, by + 11 + i, cf); gfx_pixel(bx + CAP_CLOSE_W / 2 - i, by + 11 + i, cf); }
}

static void draw_frame(GWin* w, bool active) {
    if (gfx_dark) { draw_frame_dark(w, active); return; }
    const GApp* a = apps[w->app];
    int x = w->x, y = w->y, ww = w->w, hh = w->h;
    draw_shadow(w, active);
    // glass: translucent tinted bands around the client area (the client itself is drawn by the app on top)
    unsigned int c0 = active ? 0xB6D8F4 : 0xC4D0DC, c1 = active ? 0x5E98CE : 0x8C9FB2;
    int a0 = active ? 175 : 150, a1 = active ? 150 : 135;
    gfx_blend_gv(x, y, ww, CLIENT_DY, c0, c1, a0, a1, 5, 0);                                // title band
    gfx_blend_gv(x, y + CLIENT_DY, BORDER, hh - CLIENT_DY - BORDER, c1, c1, a1, a1, 0, 0);  // left
    gfx_blend_gv(x + ww - BORDER, y + CLIENT_DY, BORDER, hh - CLIENT_DY - BORDER, c1, c1, a1, a1, 0, 0);   // right
    gfx_blend_gv(x, y + hh - BORDER, ww, BORDER, c1, c1, a1, a1, 0, 5);                     // bottom
    gfx_blend(x + 3, y + 1, ww - 6, 12, 0xFFFFFF, active ? 30 : 18);                        // soft sheen on the upper part of the title
    gfx_clip(x + 4, y + 1, ww - 8, CLIENT_DY - 2);                                          // two faint diagonal light streaks (glass reflection)
    for (int r = 0; r < CLIENT_DY - 2; r++) {
        int s = (CLIENT_DY - r);
        gfx_blend(x + ww / 4 + s, y + 1 + r, 34, 1, 0xFFFFFF, active ? 20 : 12);
        gfx_blend(x + ww / 4 + 60 + s, y + 1 + r, 12, 1, 0xFFFFFF, active ? 14 : 8);
        gfx_blend(x + (ww * 3) / 4 + s, y + 1 + r, 22, 1, 0xFFFFFF, active ? 14 : 8);
    }
    gfx_noclip();
    // outer and inner outline
    gfx_blend(x + 3, y, ww - 6, 1, 0x000000, 150);
    gfx_blend(x + 3, y + hh - 1, ww - 6, 1, 0x000000, 150);
    gfx_blend(x, y + 3, 1, hh - 6, 0x000000, 150);
    gfx_blend(x + ww - 1, y + 3, 1, hh - 6, 0x000000, 150);
    gfx_blend(x + 4, y + 1, ww - 8, 1, 0xFFFFFF, 130);
    gfx_blend(x + 1, y + 4, 1, hh - 8, 0xFFFFFF, 70);
    gfx_blend(x + ww - 2, y + 4, 1, hh - 8, 0xFFFFFF, 70);
    gfx_blend(BORDER + x - 1, y + CLIENT_DY - 1, ww - 2 * BORDER + 2, 1, 0x000000, 170);    // dark line around the client
    gfx_blend(BORDER + x - 1, y + hh - BORDER, ww - 2 * BORDER + 2, 1, 0x000000, 170);
    gfx_blend(BORDER + x - 1, y + CLIENT_DY, 1, hh - CLIENT_DY - BORDER, 0x000000, 170);
    gfx_blend(x + ww - BORDER, y + CLIENT_DY, 1, hh - CLIENT_DY - BORDER, 0x000000, 170);
    // icon + title
    const VIcon* ic = gwin_icon(w->app);
    gfx_icon(x + 9, y + 8, ic->pal, ic->p16, 16, 16);
    int bx, by;
    btn_min_pos(w, bx, by);
    gfx_clip(x + 30, y + 4, bx - 30 - x - 4 > 0 ? bx - x - 34 : 1, 24);
    gfx_text_glow(x + 32, y + 8, a->title, active ? 0xFFFFFF : 0xE8EEF4);
    gfx_noclip();
    // caption buttons
    btn_min_pos(w, bx, by);   draw_cap(bx, by, CAP_MIN_W, 0, active, hov_app == w->app && hov_btn == 0);
    btn_max_pos(w, bx, by);   draw_cap(bx, by, CAP_MAX_W, 1, active, hov_app == w->app && hov_btn == 1);
    btn_close_pos(w, bx, by); draw_cap(bx, by, CAP_CLOSE_W, 2, active, hov_app == w->app && hov_btn == 2);
}

// ---- public API ----
void gwin_open(int app) {
    if (app < 0 || app >= GA_COUNT) return;
    GWin* w = &wins[app];
    int old_front = front_app();
    if (w->open) {
        minimized[app] = false;
        raise_win(app);
        dmg_win(app);
        dmg_taskbar();
        front_changed(old_front);
        return;
    }
    const GApp* a = apps[app];
    w->open = true;
    w->app = app;
    w->cw = a->cw; w->ch = a->ch; w->maxed = false;
    w->w = a->cw + FRAME_W;
    w->h = a->ch + FRAME_H;
    int n = on_ % 8;
    int x = 90 + 28 * n, y = 50 + 28 * n;
    if (app == GA_MEDIA) { x = (GFX_W - w->w) / 2; y = 6; }          // the big player opens centred near the top
    if (x + w->w > GFX_W) x = GFX_W - w->w;
    if (y + w->h > WA_B) y = WA_B - w->h;
    if (x < WA_L) x = WA_L;
    if (y < WA_T) y = WA_T;
    w->x = x;
    w->y = y;
    for (int i = 0; i < 16; i++) w->s[i] = 0;
    minimized[app] = false;
    olist[on_] = app; on_++;
    zlist[zn] = app; zn++;
    if (a->init) a->init(w);
    dmg_win(app);
    dmg_taskbar();
    front_changed(old_front);
}

static void close_win(int app) {
    GWin* w = &wins[app];
    if (!w->open) return;
    int old_front = front_app();
    if (apps[app]->close) apps[app]->close(w);
    dmg_win(app);
    dmg_taskbar();
    w->open = false;
    minimized[app] = false;
    list_remove(zlist, zn, app);
    list_remove(olist, on_, app);
    if (dragging && drag_app == app) dragging = false;
    if (capture_app == app) capture_app = -1;
    front_changed(old_front);
}

void gwin_close(int app) {
    if (app < 0 || app >= GA_COUNT) return;
    close_win(app);
}

void gwin_draw_all() {
    int front = front_app();
    int rx, ry, rw, rh;
    gfx_get_base_clip(&rx, &ry, &rw, &rh);      // the rectangle being repainted (whole screen for a full repaint)
    for (int i = 0; i < zn; i++) {
        int a = zlist[i];
        if (minimized[a]) continue;
        GWin* w = &wins[a];
        if (w->x - SHADOW >= rx + rw || w->x + w->w + SHADOW <= rx || w->y - SHADOW >= ry + rh || w->y + w->h + SHADOW + 3 <= ry) continue;   // not in the dirty rectangle: skip
        draw_frame(w, a == front);
        int cx = w->x + BORDER, cy = w->y + CLIENT_DY;
        gfx_clip(cx, cy, wins[a].cw, wins[a].ch);
        gfx_set_remap(a != GA_PAINT && a != GA_CODE && a != GA_IMAGE && a != GA_VIDEO && a != GA_MEDIA && a != GA_ASSIST && a != GA_SNAKE && a != GA_TERMINAL && a != GA_NOTES && a != GA_FILES);   // Dark Pro: light colours become dark twins (apps that are already dark, and the Paint canvas, keep their own colours)
        gfx_fill(cx, cy, wins[a].cw, wins[a].ch, C_FACE);      // client background (the glass frame only covers the border)
        if (apps[a]->draw) apps[a]->draw(w, cx, cy);
        gfx_set_remap(false);
        gfx_noclip();
    }
}

// ---- maximise and resize (only for apps that lay themselves out at any size) ----
static bool resizable(int a) { return a == GA_NOTEPAD || a == GA_CODE || a == GA_EXPLORER || a == GA_BROWSER || a == GA_PICTURES; }
static bool resizing = false; static int resize_app = -1;
static void set_size(int a, int cw, int ch) {          // new client size: repaint the old and the new window area, tell the app
    GWin* w = &wins[a];
    dmg_win(a);
    w->cw = cw; w->ch = ch; w->w = cw + FRAME_W; w->h = ch + FRAME_H;
    if (apps[a]->resize) apps[a]->resize(w, cw, ch);
    dmg_win(a);
}
static void toggle_max(int a) {
    GWin* w = &wins[a];
    if (!resizable(a)) return;
    if (!w->maxed) {
        w->rx = w->x; w->ry = w->y; w->rw = w->cw; w->rh = w->ch; w->maxed = true;
        dmg_win(a); w->x = WA_L; w->y = WA_T;
        set_size(a, GFX_W - WA_L - FRAME_W, WA_B - WA_T - FRAME_H);       // fills the screen above the taskbar
    } else {
        w->maxed = false;
        dmg_win(a); w->x = w->rx; w->y = w->ry;
        set_size(a, w->rw, w->rh);
    }
}

bool gwin_click(int mx, int my) {
    int a = app_at_point(mx, my);
    if (a < 0) return false;
    GWin* w = &wins[a];
    int old_front = front_app();
    if (zlist[zn - 1] != a) { raise_win(a); dmg_win(a); }      // clicking a window that is not on top brings it to the front
    front_changed(old_front);
    int bx, by;
    btn_close_pos(w, bx, by);
    if (inside(mx, my, bx, by, CAP_CLOSE_W, CAP_H)) { close_win(a); return true; }
    btn_min_pos(w, bx, by);
    if (inside(mx, my, bx, by, CAP_MIN_W, CAP_H)) { minimized[a] = true; dmg_win(a); dmg_taskbar(); front_changed(a); return true; }
    btn_max_pos(w, bx, by);
    if (inside(mx, my, bx, by, CAP_MAX_W, CAP_H)) { toggle_max(a); return true; }       // does nothing for apps that cannot resize
    if (resizable(a) && !w->maxed && inside(mx, my, w->x + w->w - 10, w->y + w->h - 10, 10, 10)) {     // bottom-right corner: drag to resize
        resizing = true; resize_app = a; return true;
    }
    if (w->maxed) return true;                                                           // a maximised window cannot be dragged
    if (inside(mx, my, w->x + 3, w->y + 1, w->w - 6, CLIENT_DY - 1)) {
        dragging = true;
        drag_app = a;
        grab_x = mx - w->x;
        grab_y = my - w->y;
        return true;
    }
    int cx = w->x + BORDER, cy = w->y + CLIENT_DY;
    if (inside(mx, my, cx, cy, wins[a].cw, wins[a].ch)) {
        capture_app = a;
        if (apps[a]->click) apps[a]->click(w, mx - cx, my - cy);
        dmg_client(a);                       // a click may change anything inside the client area
    }
    return true;
}

static void hover_update(int mx, int my) {            // which caption button is the mouse over? (repaint the title bars when it changes)
    int na = -1, nb = -1;
    int a = app_at_point(mx, my);
    if (a >= 0 && !dragging) {
        GWin* w = &wins[a];
        int bx, by;
        btn_close_pos(w, bx, by); if (inside(mx, my, bx, by, CAP_CLOSE_W, CAP_H)) { na = a; nb = 2; }
        btn_max_pos(w, bx, by);   if (inside(mx, my, bx, by, CAP_MAX_W, CAP_H))   { na = a; nb = 1; }
        btn_min_pos(w, bx, by);   if (inside(mx, my, bx, by, CAP_MIN_W, CAP_H))   { na = a; nb = 0; }
    }
    if (na == hov_app && nb == hov_btn) return;
    int oa = hov_app;
    hov_app = na; hov_btn = nb;
    if (oa >= 0 && wins[oa].open && !minimized[oa]) dmg_title(oa);
    if (na >= 0) dmg_title(na);
}

bool gwin_move(int mx, int my, bool left_down) {
    hover_update(mx, my);
    if (resizing) {
        if (!left_down) { resizing = false; return false; }
        GWin* w = &wins[resize_app];
        int cw = mx - (w->x + BORDER), ch = my - (w->y + CLIENT_DY);
        int mw = GFX_W - w->x - FRAME_W, mh = WA_B - w->y - FRAME_H;
        if (cw < 360) cw = 360; if (ch < 240) ch = 240;
        if (cw > mw) cw = mw; if (ch > mh) ch = mh;
        if (cw == w->cw && ch == w->ch) return false;
        set_size(resize_app, cw, ch);
        return true;
    }
    if (dragging) {
        if (!left_down) { dragging = false; return false; }
        GWin* w = &wins[drag_app];
        int nx = mx - grab_x, ny = my - grab_y;
        if (nx < 70 - w->w) nx = 70 - w->w;
        if (nx > gfx_w - 70) nx = gfx_w - 70;
        if (ny < WA_T) ny = WA_T;
        if (ny > WA_B - 30) ny = WA_B - 30;
        if (nx == w->x && ny == w->y) return false;
        dmg_win(drag_app);                   // old position must be repainted ...
        w->x = nx;
        w->y = ny;
        dmg_win(drag_app);                   // ... and the new one
        return true;
    }
    int a = capture_app;
    if (a < 0) {
        a = front_app();
        if (a < 0) return false;
        GWin* f = &wins[a];
        if (!inside(mx, my, f->x + BORDER, f->y + CLIENT_DY, wins[a].cw, wins[a].ch)) return false;
    }
    GWin* w = &wins[a];
    if (!apps[a]->move) return false;
    if (apps[a]->move(w, mx - (w->x + BORDER), my - (w->y + CLIENT_DY), left_down)) { dmg_client(a); return true; }
    return false;
}

bool gwin_release(int mx, int my) {
    bool redraw = false;
    if (resizing) { resizing = false; redraw = true; }
    if (dragging) { dragging = false; redraw = true; }      // (nothing changed on screen: the window is already where it was dropped)
    if (capture_app >= 0) {
        int a = capture_app;
        capture_app = -1;
        GWin* w = &wins[a];
        if (w->open && apps[a]->release) {
            if (apps[a]->release(w, mx - (w->x + BORDER), my - (w->y + CLIENT_DY))) { redraw = true; dmg_client(a); }
        }
    }
    return redraw;
}

bool gwin_key(int key) {
    int a = front_app();
    if (a < 0) return false;
    if (!apps[a]->key) return false;
    if (apps[a]->key(&wins[a], key)) {
        if (wins[a].open) dmg_client(a);
        return true;
    }
    return false;
}

bool gwin_tick() {
    bool redraw = false;
    for (int i = 0; i < on_; i++) {
        int a = olist[i];
        if (apps[a]->tick && apps[a]->tick(&wins[a])) {
            if (!minimized[a]) { redraw = true; dmg_client(a); }     // only this window's client area needs repainting
        }
    }
    return redraw;
}

int gwin_count() { return on_; }

int gwin_app_at(int i) {
    if (i < 0 || i >= on_) return -1;
    return olist[i];
}

bool gwin_is_front(int i) {
    if (i < 0 || i >= on_) return false;
    return olist[i] == front_app();
}

void gwin_focus(int i) {
    if (i < 0 || i >= on_) return;
    int a = olist[i];
    int old_front = front_app();
    if (minimized[a]) {
        minimized[a] = false;
        raise_win(a);
    } else if (a == front_app()) {
        minimized[a] = true;
    } else {
        raise_win(a);
    }
    dmg_win(a);
    dmg_taskbar();
    front_changed(old_front);
}

void gwin_cycle() {
    if (on_ < 2) return;
    int f = front_app(), idx = -1;
    for (int i = 0; i < on_; i++) if (olist[i] == f) idx = i;
    gwin_focus((idx + 1) % on_);              // the next one along the taskbar (never the front one itself, so it never minimises)
}

// Damage every open, visible text-app window (their contents change by themselves; see gfx_task.h).
void gwin_damage_text_windows() {
    for (int a = GA_NOTES; a <= GA_SETTINGS; a++)
        if (wins[a].open && !minimized[a]) dmg_win(a);
}

bool gwin_hit(int mx, int my) {
    return app_at_point(mx, my) >= 0;
}
