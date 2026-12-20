// XIE: the five old text apps (Notes, Files, Terminal, Snake, Settings) as real windows.
// All the work is done by the coroutine runtime in gfx_task.cpp; these are thin window callbacks.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_text.h"
#include "gfx_task.h"

// provided by gfx_task.cpp
void textwin_start(int i, int wx, int wy);
bool textwin_send(int i, int code, int x, int y, int wx, int wy);
bool textwin_finished(int i);
void textwin_draw(int i, int cx, int cy);
void textwin_clock(int i);
void textwin_stop(int i);

static int idx(GWin* w) { return w->app - GA_NOTES; }

// If the app ended by itself (Esc / exit) close its window now. Safe here: we are called from the shell loop, not from draw.
static void reap(GWin* w) {
    int i = idx(w);
    if (textwin_finished(i)) {
        gwin_close(w->app);
    }
}

static void tw_init(GWin* w) { textwin_start(idx(w), w->x, w->y); }
static void tw_draw(GWin* w, int cx, int cy) { textwin_draw(idx(w), cx, cy); }

static bool tw_click(GWin* w, int x, int y) {
    textwin_send(idx(w), 5, x, y, w->x, w->y);
    reap(w);
    return true;
}

static bool tw_move(GWin* w, int x, int y, bool left_down) {
    (void)left_down;
    if (x < 0 || y < 0 || x >= 640 || y >= 400) {
        return false;                       // only moves over the client are forwarded
    }
    bool changed = textwin_send(idx(w), 6, x, y, w->x, w->y);
    reap(w);
    return changed;
}

static bool tw_release(GWin* w, int x, int y) {
    bool changed = textwin_send(idx(w), 20, x, y, w->x, w->y);
    reap(w);
    return changed;
}

static bool tw_key(GWin* w, int key) {
    textwin_send(idx(w), key, 0, 0, w->x, w->y);
    reap(w);
    return true;
}

static bool tw_tick(GWin* w) {
    textwin_clock(idx(w));
    return true;
}

static void tw_close(GWin* w) { textwin_stop(idx(w)); }

#define TW(name, ttl) const GApp name = { ttl, 0, 640, 400, tw_init, tw_draw, tw_click, tw_move, tw_release, tw_key, tw_tick, tw_close };
TW(gapp_notes, "Notes") TW(gapp_files, "Files") TW(gapp_terminal, "Terminal") TW(gapp_snake, "Snake") TW(gapp_settings, "Settings")
