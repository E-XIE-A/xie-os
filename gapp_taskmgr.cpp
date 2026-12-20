// XIE Task Manager: the open windows (select one and press End Task), memory use and uptime.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#ifndef UAPP_BUILD
#include "gfx_vista.h"

struct Block { unsigned int size; unsigned int free; Block* next; unsigned int magic; };   // same as kernel.cpp
extern Block* heap_first;
extern volatile unsigned int ticks;
#endif

#define TW 480
#define TH 360
static int sel = 0;

static int num(char* o, unsigned v) { char t[12]; int n = 0, l = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) o[l++] = t[--n]; o[l] = 0; return l; }
static void cat(char* d, const char* s) { while (*d) d++; while ((*d++ = *s++)) {} }

static void tm_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, TW, TH, 0xFFFFFF);
    gfx_gradient_v(cx, cy, TW, 30, 0xF4F8FD, 0xDCE6F2); gfx_hline(cx, cy + 29, TW, 0xA9BBD2);
    gfx_text_bold(cx + 12, cy + 7, "Running windows", 0x1F3A5F, -1);
#ifdef UAPP_BUILD
    int n = u_win_count();
#else
    int n = gwin_count();
#endif
    if (sel >= n) sel = n - 1;
    if (sel < 0) sel = 0;
    gfx_text(cx + 40, cy + 38, "Name", 0x2A3A4C, -1); gfx_text(cx + 330, cy + 38, "Status", 0x2A3A4C, -1);
    gfx_hline(cx, cy + 58, TW, 0xBCC9DA);
    for (int i = 0; i < n && i < 9; i++) {
        int y = cy + 62 + i * 22;
        if (i == sel) { gfx_fill(cx + 4, y, TW - 8, 22, 0xD3E6FA); gfx_rect(cx + 4, y, TW - 8, 22, 0x7DA2CE); }
#ifdef UAPP_BUILD
        const UaSysWin* uw = u_win_at(i); if (!uw) break;                  // the kernel tells us each window's name, icon and whether it is in front
        gfx_icon(cx + 12, y + 3, uw->pal, uw->px, 16, 16);
        gfx_text(cx + 40, y + 3, uw->title, 0x101820, -1);
        gfx_text(cx + 330, y + 3, uw->front ? "In front" : "Running", 0x405060, -1);
#else
        int app = gwin_app_at(i);
        const VIcon* ic = gwin_icon(app);
        gfx_icon(cx + 12, y + 3, ic->pal, ic->p16, 16, 16);
        gfx_text(cx + 40, y + 3, gwin_title(app), 0x101820, -1);
        gfx_text(cx + 330, y + 3, gwin_is_front(i) ? "In front" : "Running", 0x405060, -1);
#endif
    }
    if (n == 0) gfx_text(cx + 40, cy + 72, "No windows are open", 0x6A7886, -1);
    // End Task button
    gfx_gradient_v(cx + TW - 112, cy + 268, 100, 26, 0xFDFEFF, 0xDCE6F2); gfx_rect(cx + TW - 112, cy + 268, 100, 26, 0x8CA2BD);
    gfx_text(cx + TW - 112 + 14, cy + 273, "End Task", 0x14202E, -1);
    // memory
#ifdef UAPP_BUILD
    const UaSys* us = u_sys(); unsigned used = us->heap_used, total = us->heap_total; unsigned ticks = us->ticks;
#else
    unsigned used = 0, avail = 0;
    for (Block* b = heap_first; b; b = b->next) { if (b->free) avail += b->size; else used += b->size; }
    unsigned total = used + avail;
#endif
    gfx_hline(cx, cy + 300, TW, 0xBCC9DA);
    gfx_text(cx + 12, cy + 308, "Memory (heap)", 0x2A3A4C, -1);
    gfx_fill(cx + 140, cy + 309, 220, 14, 0xE8EEF6); gfx_rect(cx + 140, cy + 309, 220, 14, 0x8CA2BD);
    if (total) gfx_fill(cx + 141, cy + 310, (int)((used / 1024) * 218 / (total / 1024 ? total / 1024 : 1)), 12, 0x4C9AE8);
    char s[64]; s[0] = 0; char t[12];
    num(t, used / 1024); cat(s, t); cat(s, " KB of "); num(t, total / 1048576); cat(s, t); cat(s, " MB used");
    gfx_text(cx + 12, cy + 332, s, 0x405060, -1);
    unsigned secs = ticks / 100;
    char u[40]; u[0] = 0; cat(u, "Uptime  "); num(t, secs / 3600); cat(u, t); cat(u, "h "); num(t, (secs / 60) % 60); cat(u, t); cat(u, "m "); num(t, secs % 60); cat(u, t); cat(u, "s");
    gfx_text(cx + TW - 8 * 24 - 12, cy + 332, u, 0x405060, -1);
}
static bool tm_click(GWin* w, int x, int y) {
    (void)w;
#ifdef UAPP_BUILD
    int n = u_win_count();
#define TM_APP_AT(i) (u_win_at(i) ? u_win_at(i)->app : -1)
#define TM_CLOSE(a) do { if ((a) >= 0) u_win_close(a); } while (0)
#else
    int n = gwin_count();
#define TM_APP_AT(i) gwin_app_at(i)
#define TM_CLOSE(a) gwin_close(a)
#endif
    if (y >= 62 && y < 62 + 9 * 22 && x < TW) { int i = (y - 62) / 22; if (i < n) sel = i; return true; }
    if (x >= TW - 112 && x < TW - 12 && y >= 268 && y < 294 && sel < n) { TM_CLOSE(TM_APP_AT(sel)); return true; }
    return false;
}
static bool tm_key(GWin* w, int key) {
    (void)w;
#ifdef UAPP_BUILD
    int n = u_win_count();
#else
    int n = gwin_count();
#endif
    if (key == 1 && sel > 0) { sel--; return true; }
    if (key == 2 && sel < n - 1) { sel++; return true; }
    if ((key == 16 || key == 127) && sel < n) { TM_CLOSE(TM_APP_AT(sel)); return true; }
    return false;
}
static bool tm_tick(GWin* w) { (void)w; return true; }

const GApp gapp_taskmgr = { "Task Manager", icon16_sysinfo, TW, TH, 0, tm_draw, tm_click, 0, 0, tm_key, tm_tick, 0 };
