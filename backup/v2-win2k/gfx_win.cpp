// XIE window manager (Windows 2000 look). Implements every gwin_* function from gfx_win.h.
#include "gfx.h"
#include "gfx_win.h"

static const GApp* const apps[GA_COUNT] = { &gapp_calc, &gapp_sysinfo, &gapp_paint, &gapp_mines,
    &gapp_notes, &gapp_files, &gapp_terminal, &gapp_snake, &gapp_settings };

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

#define BORDER 4
#define TITLE_H 18
#define CLIENT_DY 24              // client top = window y + 24
#define FRAME_W 8                 // left+right border
#define FRAME_H 28                // top (24) + bottom border (4)
#define TASKBAR_Y 572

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
    if (r.x1 > 800) r.x1 = 800;
    if (r.y1 > 600) r.y1 = 600;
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
void gwin_damage_all() { dmg_n = 0; gwin_damage_rect(0, 0, 800, 600); }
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
static void dmg_win(int a) { GWin* w = &wins[a]; gwin_damage_rect(w->x, w->y, w->w, w->h); }
static void dmg_client(int a) { GWin* w = &wins[a]; gwin_damage_rect(w->x + BORDER, w->y + CLIENT_DY, apps[a]->cw, apps[a]->ch); }
static void dmg_title(int a) { GWin* w = &wins[a]; gwin_damage_rect(w->x, w->y, w->w, CLIENT_DY); }
static void dmg_taskbar() { gwin_damage_rect(0, TASKBAR_Y, 800, 600 - TASKBAR_Y); }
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

// ---- title bar buttons (16 x 14) ----
static void btn_close_pos(GWin* w, int& bx, int& by) { bx = w->x + w->w - BORDER - 2 - 16; by = w->y + BORDER + 2; }
static void btn_min_pos(GWin* w, int& bx, int& by)   { bx = w->x + w->w - BORDER - 2 - 16 - 2 - 32; by = w->y + BORDER + 2; }
static void btn_max_pos(GWin* w, int& bx, int& by)   { bx = w->x + w->w - BORDER - 2 - 16 - 2 - 16; by = w->y + BORDER + 2; }

static void draw_small_button(int bx, int by) {
    gfx_fill(bx, by, 16, 14, C_FACE);
    gfx_bevel(bx, by, 16, 14, GFX_RAISED);
}

static void draw_frame(GWin* w, bool active) {
    const GApp* a = apps[w->app];
    gfx_fill(w->x, w->y, w->w, w->h, C_FACE);
    gfx_bevel(w->x, w->y, w->w, w->h, GFX_RAISED);
    int tx = w->x + BORDER, ty = w->y + BORDER, tw = w->w - 2 * BORDER;
    if (active) gfx_gradient_h(tx, ty, tw, TITLE_H, C_TITLE_A, C_TITLE_B);
    else        gfx_gradient_h(tx, ty, tw, TITLE_H, C_INACT_A, C_INACT_B);
    if (a->icon16) gfx_sprite(tx + 2, ty + 1, a->icon16, 16, 16);
    // title text, clipped so it never runs under the buttons
    gfx_clip(tx + 20, ty, tw - 20 - 70, TITLE_H);
    gfx_text_bold(tx + 22, ty + 1, a->title, active ? 0xFFFFFF : 0xD4D0C8, -1);
    gfx_noclip();
    int bx, by;
    // minimize [_]
    btn_min_pos(w, bx, by);
    draw_small_button(bx, by);
    gfx_fill(bx + 4, by + 9, 6, 2, C_TEXT);
    // maximize (disabled, greyed)
    btn_max_pos(w, bx, by);
    draw_small_button(bx, by);
    gfx_rect(bx + 4, by + 3, 9, 8, C_HILITE);
    gfx_rect(bx + 3, by + 2, 9, 8, C_SHADOW);
    gfx_hline(bx + 4, by + 3, 7, C_SHADOW);
    // close [X]
    btn_close_pos(w, bx, by);
    draw_small_button(bx, by);
    for (int i = 0; i < 8; i++) {
        gfx_pixel(bx + 4 + i, by + 3 + i, C_TEXT);
        gfx_pixel(bx + 5 + i, by + 3 + i, C_TEXT);
        gfx_pixel(bx + 11 - i, by + 3 + i, C_TEXT);
        gfx_pixel(bx + 12 - i, by + 3 + i, C_TEXT);
    }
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
    w->w = a->cw + FRAME_W;
    w->h = a->ch + FRAME_H;
    int n = on_ % 8;
    int x = 90 + 28 * n, y = 50 + 28 * n;
    if (x + w->w > 800) x = 800 - w->w;
    if (y + w->h > TASKBAR_Y) y = TASKBAR_Y - w->h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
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
        if (w->x >= rx + rw || w->x + w->w <= rx || w->y >= ry + rh || w->y + w->h <= ry) continue;   // not in the dirty rectangle: skip
        draw_frame(w, a == front);
        int cx = w->x + BORDER, cy = w->y + CLIENT_DY;
        gfx_clip(cx, cy, apps[a]->cw, apps[a]->ch);
        if (apps[a]->draw) apps[a]->draw(w, cx, cy);
        gfx_noclip();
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
    if (inside(mx, my, bx, by, 16, 14)) { close_win(a); return true; }
    btn_min_pos(w, bx, by);
    if (inside(mx, my, bx, by, 16, 14)) { minimized[a] = true; dmg_win(a); dmg_taskbar(); front_changed(a); return true; }
    btn_max_pos(w, bx, by);
    if (inside(mx, my, bx, by, 16, 14)) return true;   // disabled
    if (inside(mx, my, w->x + BORDER, w->y + BORDER, w->w - 2 * BORDER, TITLE_H)) {
        dragging = true;
        drag_app = a;
        grab_x = mx - w->x;
        grab_y = my - w->y;
        return true;
    }
    int cx = w->x + BORDER, cy = w->y + CLIENT_DY;
    if (inside(mx, my, cx, cy, apps[a]->cw, apps[a]->ch)) {
        capture_app = a;
        if (apps[a]->click) apps[a]->click(w, mx - cx, my - cy);
        dmg_client(a);                       // a click may change anything inside the client area
    }
    return true;
}

bool gwin_move(int mx, int my, bool left_down) {
    if (dragging) {
        if (!left_down) { dragging = false; return false; }
        GWin* w = &wins[drag_app];
        int nx = mx - grab_x, ny = my - grab_y;
        if (nx < 70 - w->w) nx = 70 - w->w;
        if (nx > gfx_w - 70) nx = gfx_w - 70;
        if (ny < 0) ny = 0;
        if (ny > TASKBAR_Y - 30) ny = TASKBAR_Y - 30;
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
        if (!inside(mx, my, f->x + BORDER, f->y + CLIENT_DY, apps[a]->cw, apps[a]->ch)) return false;
    }
    GWin* w = &wins[a];
    if (!apps[a]->move) return false;
    if (apps[a]->move(w, mx - (w->x + BORDER), my - (w->y + CLIENT_DY), left_down)) { dmg_client(a); return true; }
    return false;
}

bool gwin_release(int mx, int my) {
    bool redraw = false;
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

// Damage every open, visible text-app window (their contents change by themselves; see gfx_task.h).
void gwin_damage_text_windows() {
    for (int a = GA_NOTES; a <= GA_SETTINGS; a++)
        if (wins[a].open && !minimized[a]) dmg_win(a);
}

bool gwin_hit(int mx, int my) {
    return app_at_point(mx, my) >= 0;
}
