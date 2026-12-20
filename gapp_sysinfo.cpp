// XIE System Properties window.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"

#ifdef UAPP_BUILD
// in the box: the machine state comes from the kernel as a checked snapshot (UAS_SYS), not from kernel variables
#define ticks (u_sys()->ticks)
#define OSNAME (u_sys()->os_name)
#else
// Declarations identical to kernel.cpp (heap and file table bookkeeping).
struct Block {
    unsigned int size;
    unsigned int free;
    Block* next;
    unsigned int magic;
};
struct File {
    char name[16];
    char* data;
    unsigned int size;
    bool used;
};
extern Block* heap_first;
extern File files[16];
extern char os_name[16];
extern volatile unsigned int ticks;
extern bool disk_present;
extern bool mouse_present;
#define OSNAME os_name
#endif

static int put_num(char* out, unsigned int u) {
    char tmp[12];
    int n = 0, len = 0;
    if (u == 0) tmp[n++] = '0';
    while (u > 0) { tmp[n++] = (char)('0' + u % 10); u /= 10; }
    while (n > 0) out[len++] = tmp[--n];
    out[len] = 0;
    return len;
}

static int put_str(char* out, const char* s) {
    int i = 0;
    while (s[i]) { out[i] = s[i]; i++; }
    out[i] = 0;
    return i;
}

static void group(int x, int y, int w, int h, const char* label) {
    gfx_bevel(x, y + 8, w, h - 8, GFX_ETCHED);
    int lw = gfx_text_width(label);
    gfx_fill(x + 8, y, lw + 6, 16, C_FACE);
    gfx_text(x + 11, y, label, C_TEXT, -1);
}

static void row(int cx, int y, const char* label, const char* value) {
    gfx_text(cx + 22, y, label, C_TEXT, -1);
    gfx_text(cx + 112, y, value, C_TEXT, -1);
}

static void sys_init(GWin* w) { w->s[0] = -1; }

static void sys_draw(GWin* w, int cx, int cy) {
    (void)w;
    char buf[48];
    // header band
    gfx_fill(cx, cy, 330, 52, C_WHITE);
    gfx_hline(cx, cy + 52, 330, C_SHADOW);
    gfx_sprite(cx + 12, cy + 10, icon32_computer, 32, 32);
    gfx_text_bold(cx + 56, cy + 8, "XIE", C_TEXT, -1);
    gfx_text(cx + 56, cy + 28, "Version 2.0 (pixel mode)", C_TEXT, -1);

    // Computer
    group(cx + 8, cy + 58, 314, 74, "Computer");
    row(cx, cy + 80, "System:", OSNAME);
    row(cx, cy + 96, "Display:", "1024 x 768, 32-bit colour");
    unsigned int secs = ticks / 100;
    int n = 0;
    unsigned int h = secs / 3600, m = (secs / 60) % 60, s = secs % 60;
    if (h > 0) { n += put_num(buf + n, h); buf[n++] = ':'; if (m < 10) buf[n++] = '0'; }
    n += put_num(buf + n, m);
    buf[n++] = ':';
    if (s < 10) buf[n++] = '0';
    n += put_num(buf + n, s);
    buf[n] = 0;
    row(cx, cy + 112, "Uptime:", buf);

    // Resources
#ifdef UAPP_BUILD
    const UaSys* us = u_sys();
    unsigned int used = us->heap_used, avail = us->heap_total - us->heap_used;
    int fc = us->files_used;
    bool disk_present = us->disk_present != 0, mouse_present = us->mouse_present != 0;
#else
    unsigned int used = 0, avail = 0;
    Block* b = heap_first;
    while (b != 0) {
        if (b->free) avail += b->size; else used += b->size;
        b = b->next;
    }
    int fc = 0;
    for (int i = 0; i < 16; i++) if (files[i].used) fc++;
#endif
    group(cx + 8, cy + 138, 314, 90, "Resources");
    n = put_num(buf, used / 1024);
    n += put_str(buf + n, " KB used / ");
    n += put_num(buf + n, avail / 1024);
    put_str(buf + n, " KB free");
    row(cx, cy + 160, "Memory:", buf);
    n = put_num(buf, fc);
    put_str(buf + n, " of 16");
    row(cx, cy + 176, "Files:", buf);
    row(cx, cy + 192, "Data disk:", disk_present ? "found" : "not found");
    row(cx, cy + 208, "Mouse:", mouse_present ? "found" : "not found");
}

static bool sys_tick(GWin* w) {
    int secs = (int)(ticks / 100);
    if (secs == w->s[0]) return false;
    w->s[0] = secs;
    return true;
}

const GApp gapp_sysinfo = {
    "System Properties", icon16_sysinfo, 330, 236,
    sys_init, sys_draw, 0, 0, 0, 0, sys_tick, 0
};
