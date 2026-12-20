// uapp_app.cpp - the generic ring 3 "main" for an app that was written for the old in-kernel window contract (GApp in gfx_win.h).
// It is compiled once per app with -DUA_APPSYM=gapp_xxx; the app's own source file is compiled next to it with the compat headers in uacompat/.
#include "gfx_win.h"
#include "uapp_rt.h"
extern const GApp UA_APPSYM;
void ua_app_open(const char* path) __attribute__((weak));   // an app that can open a file (UA_OPEN) defines this
static GWin g_win;
int ua_event(unsigned int cmd) {
    UaMail* m = UA_MAILBOX;
    const GApp& a = UA_APPSYM;
    switch (cmd) {
        case UA_INIT: g_win.open = true; g_win.w = a.cw; g_win.h = a.ch; g_win.cw = a.cw; g_win.ch = a.ch; if (a.init) a.init(&g_win); return 1;
        case UA_DRAW: if (a.draw) a.draw(&g_win, 0, 0); return 1;
        case UA_CLICK: return a.click ? a.click(&g_win, m->a0, m->a1) : 0;
        case UA_MOVE: return a.move ? a.move(&g_win, m->a0, m->a1, m->a2 != 0) : 0;
        case UA_RELEASE: return a.release ? a.release(&g_win, m->a0, m->a1) : 0;
        case UA_KEY: return a.key ? a.key(&g_win, m->a0) : 0;
        case UA_TICK: return a.tick ? a.tick(&g_win) : 0;
        case UA_OPEN: if (ua_app_open) { ua_app_open(m->path); return 1; } return 0;
        case UA_RESIZE: g_win.cw = m->a0; g_win.ch = m->a1; if (a.resize) a.resize(&g_win, m->a0, m->a1); return 1;
        case UA_CLOSE: if (a.close) a.close(&g_win); return 0;
    }
    return 0;
}
