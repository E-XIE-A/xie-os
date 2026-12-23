// gapp_r3_apps.cpp - the window side (inside the kernel) of every app that runs in RING 3 in its own box (see ua.h, gfx_uapp.cpp).
//
// For each app this file defines the GApp the window manager knows. The window only forwards keys, clicks and timer ticks to the app's box and
// draws the (checked) draw commands the app sends back. If the machine cannot run a box (no PAE/NX, too little RAM), if all boxes are taken, or if
// the app does not start, the old in-kernel version of the app (the same source file, compiled with its name changed to gapp_xxx_k) is used.
// If a running app breaks a rule, the window shows why and "click to start again": only that app is lost.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_uapp.h"
#include "ua.h"
#include "ua_layout.h"

struct R3State { int slot; bool r3; bool notified; char pend[128]; int cx, cy, cw, ch; };

static void scp(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }

struct R3Img { const unsigned char* start; const unsigned char* end; unsigned int text_end; const char* title; const GApp* fb; int span; };

static bool r3_start(R3State& s, const R3Img& im) {
    return uapp_start(s.slot, im.start, (unsigned int)(im.end - im.start), im.text_end);
}
static void r3_open_pending(R3State& s) { if (s.pend[0] && uapp_alive(s.slot)) { uapp_open_path(s.slot, s.pend); s.pend[0] = 0; } }
static void r3_init(R3State& s, const R3Img& im, GWin* w) {
    s.notified = false;
    s.slot = uapp_alloc(im.span);
    s.r3 = false;
    if (s.slot >= 0) { s.r3 = r3_start(s, im); if (!s.r3) { uapp_free(s.slot); s.slot = -1; } }
    if (!s.r3) { if (im.fb->init) im.fb->init(w); return; }
    r3_open_pending(s);
}
static void r3_draw(R3State& s, const R3Img& im, GWin* w, int cx, int cy) {
    s.cx = cx; s.cy = cy; s.cw = w->w; s.ch = w->h;
    if (!s.r3) { im.fb->draw(w, cx, cy); return; }
    int W = w->cw, H = w->ch;                                    // the window's size right now (it can be maximised or resized)
    if (uapp_alive(s.slot) && uapp_draw(s.slot, cx, cy, W, H)) return;
    char t[64]; int n = 0; for (; im.title[n] && n < 40; n++) t[n] = im.title[n]; const char* sfx = " was stopped"; for (int i = 0; sfx[i]; i++) t[n++] = sfx[i]; t[n] = 0;
    gfx_fill(cx, cy, W, H, 0xFFFFFF);
    gfx_fill(cx, cy, W, 34, 0xF6D5D5);
    gfx_text(cx + 12, cy + 9, t, 0x701010, -1);
    gfx_text(cx + 12, cy + 56, "The app broke a safety rule (or ran too long)", 0x203040, -1);
    gfx_text(cx + 12, cy + 76, "and the system stopped it.", 0x203040, -1);
    gfx_text(cx + 12, cy + 98, "Nothing else was affected. Reason:", 0x203040, -1);
    const char* why = uapp_why(s.slot);
    gfx_text(cx + 12, cy + 120, why[0] ? why : "(unknown)", 0x701010, -1);
    gfx_text(cx + 12, cy + 160, "Click in this window to start it again.", 0x1F5FA0, -1);
}
static void r3_resize(R3State& s, GWin* w) { if (s.r3 && uapp_alive(s.slot)) uapp_event(s.slot, UA_RESIZE, w->cw, w->ch, 0, 0); }
static bool r3_click(R3State& s, const R3Img& im, GWin* w, int x, int y) {
    if (!s.r3) return im.fb->click ? im.fb->click(w, x, y) : false;
    if (!uapp_alive(s.slot)) { s.notified = false; r3_start(s, im); r3_open_pending(s); return true; }
    return uapp_event(s.slot, UA_CLICK, x, y, 0, 0) != 0;       // -1 (the app was just stopped) also redraws: it shows why
}
static bool r3_move(R3State& s, const R3Img& im, GWin* w, int x, int y, bool d) {
    if (!s.r3) return im.fb->move ? im.fb->move(w, x, y, d) : false;
    if (!uapp_alive(s.slot)) return false;
    return uapp_event(s.slot, UA_MOVE, x, y, d ? 1 : 0, 0) != 0;
}
static bool r3_release(R3State& s, const R3Img& im, GWin* w, int x, int y) {
    if (!s.r3) return im.fb->release ? im.fb->release(w, x, y) : false;
    if (!uapp_alive(s.slot)) return false;
    return uapp_event(s.slot, UA_RELEASE, x, y, 0, 0) != 0;
}
static bool r3_key(R3State& s, const R3Img& im, GWin* w, int key) {
    if (!s.r3) return im.fb->key ? im.fb->key(w, key) : false;
    if (!uapp_alive(s.slot)) return false;
    return uapp_event(s.slot, UA_KEY, key, 0, 0, 0) != 0;
}
static bool r3_tick(R3State& s, const R3Img& im, GWin* w) {
    if (!s.r3) return im.fb->tick ? im.fb->tick(w) : false;
    if (!uapp_alive(s.slot)) { bool r = !s.notified; s.notified = true; return r; }
    if (s.pend[0]) { r3_open_pending(s); return true; }
    return uapp_event(s.slot, UA_TICK, 0, 0, 0, 0) != 0;
}
static void r3_close(R3State& s, const R3Img& im, GWin* w) {
    if (!s.r3) { if (im.fb->close) im.fb->close(w); return; }
    uapp_free(s.slot); s.slot = -1; s.r3 = false;
}

// One block per app: the binary linked in by build.sh (xxx_app.bin), the window contract wrappers, and the GApp.
#define R3_APP(ID, TITLE, ICON, W, H, HAS_TICK, HAS_MOVE, WIDE)                                                                        \
    extern const GApp gapp_##ID##_k;                                                                                               \
    extern "C" const unsigned char _binary_##ID##_app_bin_start[];                                                                 \
    extern "C" const unsigned char _binary_##ID##_app_bin_end[];                                                                   \
    static R3State st_##ID = { -1, false, false, { 0 } };                                                                          \
    static const R3Img im_##ID = { _binary_##ID##_app_bin_start, _binary_##ID##_app_bin_end, UA_TEXT_END_##ID, TITLE, &gapp_##ID##_k, WIDE }; \
    static void i_##ID(GWin* w) { r3_init(st_##ID, im_##ID, w); }                                                                  \
    static void d_##ID(GWin* w, int cx, int cy) { r3_draw(st_##ID, im_##ID, w, cx, cy); }                                          \
    static bool c_##ID(GWin* w, int x, int y) { return r3_click(st_##ID, im_##ID, w, x, y); }                                      \
    static bool m_##ID(GWin* w, int x, int y, bool d) { return r3_move(st_##ID, im_##ID, w, x, y, d); }                            \
    static bool r_##ID(GWin* w, int x, int y) { return r3_release(st_##ID, im_##ID, w, x, y); }                                    \
    static bool k_##ID(GWin* w, int k) { return r3_key(st_##ID, im_##ID, w, k); }                                                  \
    static bool t_##ID(GWin* w) { return r3_tick(st_##ID, im_##ID, w); }                                                           \
    static void x_##ID(GWin* w) { r3_close(st_##ID, im_##ID, w); }                                                                 \
    static void rz_##ID(GWin* w, int, int) { r3_resize(st_##ID, w); }                                                              \
    const GApp gapp_##ID = { TITLE, ICON, W, H, i_##ID, d_##ID, c_##ID, HAS_MOVE ? m_##ID : 0, HAS_MOVE ? r_##ID : 0, k_##ID, HAS_TICK ? t_##ID : 0, x_##ID, rz_##ID };

// Notepad: the old in-kernel version (gapp_notepad.cpp) is the fallback and has its own file request function.
void notepad_k_request_file(const char* p);
R3_APP(notepad, "Notepad", icon16_notes, 700, 470, 1, 0, false)
void notepad_request_file(const char* p) {                      // called by the Files app
    scp(st_notepad.pend, p, 128);
    if (!uapp_ready()) notepad_k_request_file(p);
}
R3_APP(calc, "Calculator", icon16_calc, 224, 216, 0, 1, false)
R3_APP(clock, "Clock and Calendar", icon16_clock, 560, 340, 1, 0, false)
R3_APP(mines, "Minesweeper", icon16_mines, 190, 255, 1, 1, false)
R3_APP(paint, "Paint", icon16_paint, 420, 330, 0, 1, false)
R3_APP(help, "Help", icon16_notes, 760, 500, 0, 0, false)
R3_APP(pictures, "Pictures", icon16_files, 800, 560, 1, 0, 2)
bool r3_pictures_request(const char* dirpath, const char* name) {   // called by the Files app / Assistant through pictures_request_file()
    if (!uapp_ready()) return false;
    char* d = st_pictures.pend; scp(d, dirpath, 100);
    int n = 0; while (d[n]) n++;
    if (n == 0 || d[n - 1] != '/') d[n++] = '/';
    for (int i = 0; name[i] && n < 127; i++) d[n++] = name[i];
    d[n] = 0;
    return true;
}
static void nofb_draw_code(GWin*, int cx, int cy);
extern const GApp gapp_code_k;
const GApp gapp_code_k = { "Code", icon16_notes, 900, 560, 0, nofb_draw_code, 0, 0, 0, 0, 0, 0 };
R3_APP(code, "Code", icon16_notes, 900, 560, 1, 1, false)
R3_APP(explorer, "Files", icon16_files, 780, 500, 0, 1, false)
// Photo Lab has no copy inside the kernel: it opens files that strangers may have made, so it is only ever run in a box. If no box is free, this says why.
extern const GApp gapp_image_k;
static void nofb_draw_t(const char* name, const char* size, int cx, int cy) {
    char t[64]; int n = 0; for (; name[n] && n < 30; n++) t[n] = name[n]; const char* sfx = " needs a free sandbox box"; for (int i = 0; sfx[i]; i++) t[n++] = sfx[i]; t[n] = 0;
    gfx_fill(cx, cy, 900, 600, 0xFFFFFF);
    gfx_fill(cx, cy, 900, 34, 0xF6E8C8);
    gfx_text(cx + 12, cy + 9, t, 0x5A3A00, -1);
    gfx_text(cx + 12, cy + 56, name, 0x203040, -1); gfx_text(cx + 12 + gfx_text_width(name) + 8, cy + 56, "only runs inside its own protected box", 0x203040, -1);
    gfx_text(cx + 12, cy + 78, size, 0x203040, -1);
    gfx_text(cx + 12, cy + 100, "Close some other apps (Pictures, Files and the Media Player use boxes too), then open it again.", 0x203040, -1);
    gfx_text(cx + 12, cy + 122, "The PC also needs PAE + NX and 128 MB of RAM.", 0x203040, -1);
}
static void nofb_draw_image(GWin*, int cx, int cy) { nofb_draw_t("Photo Lab", "(16 MB of the 24 MB that the boxes share).", cx, cy); }
static void nofb_draw_video(GWin*, int cx, int cy) { nofb_draw_t("Video Editor", "(8 MB of the 24 MB that the boxes share).", cx, cy); }
static void nofb_draw_code(GWin*, int cx, int cy) { nofb_draw_t("Code", "(4 MB of the 24 MB that the boxes share).", cx, cy); }
const GApp gapp_image_k = { "Photo Lab", icon16_paint, 900, 600, 0, nofb_draw_image, 0, 0, 0, 0, 0, 0 };
extern const GApp gapp_video_k;
const GApp gapp_video_k = { "Video Editor", icon16_notes, 900, 600, 0, nofb_draw_video, 0, 0, 0, 0, 0, 0 };
R3_APP(image, "Photo Lab", icon16_paint, 900, 600, 0, 1, 4)
// Beats makes its own sound and touches no files, but like the other big apps it only runs in a box (no in-kernel copy).
extern const GApp gapp_beats_k;
static void nofb_draw_beats(GWin*, int cx, int cy) { nofb_draw_t("Beats", "(4 MB of the 24 MB that the boxes share).", cx, cy); }
const GApp gapp_beats_k = { "Beats", icon16_notes, 560, 356, 0, nofb_draw_beats, 0, 0, 0, 0, 0, 0 };
R3_APP(pdf, "PDF Reader", icon16_calc, 650, 520, 0, 0, 2)
R3_APP(units, "Unit Converter", icon16_calc, 436, 364, 0, 0, false)
R3_APP(cal, "Calendar", icon16_calc, 420, 330, 0, 0, false)
R3_APP(todo, "To-Do", icon16_calc, 460, 400, 0, 0, false)
R3_APP(beats, "Beats", icon16_notes, 560, 356, 1, 0, false)
R3_APP(media, "XIE Media Player", 0, 940, 610, 1, 1, 2)
static void r3_video_pulse();
static void r3_beats_pulse();
bool r3_media_fast() {
    uapp_sys_pump();                                                   // window opens / closes that the small system apps asked for
    r3_beats_pulse();
    r3_video_pulse();                                                  // the desktop's 50 ms timer: let the player animate and keep the picture in step with the sound
    R3State& s = st_media;
    if (!s.r3 || !uapp_alive(s.slot)) return false;
    if (uapp_event(s.slot, UA_TICK, 0, 0, 0, 0) != 0) gwin_damage_rect(s.cx, s.cy, s.cw, s.ch);
    return true;
}
bool r3_media_request(const char* name) {                              // called by the Files app through media_request_file()
    if (!uapp_ready()) return false;
    scp(st_media.pend, name, 128);
    return true;
}
// The Assistant keeps its conversation and its reminders ("remind me in 10 minutes") while its window is closed, so closing the window does NOT free its box:
// the box stays (hidden) and gets a tick every second from the desktop. It uses one of the six boxes from its first opening until the PC is shut down.
extern const GApp gapp_assist_k;
static void nofb_draw_assist(GWin*, int cx, int cy);
const GApp gapp_assist_k = { "Assistant", icon16_notes, 560, 480, 0, nofb_draw_assist, 0, 0, 0, 0, 0, 0 };
extern "C" const unsigned char _binary_assist_app_bin_start[];
extern "C" const unsigned char _binary_assist_app_bin_end[];
static R3State st_assist = { -1, false, false, { 0 } };
static bool g_assist_hidden = false;
static const R3Img im_assist = { _binary_assist_app_bin_start, _binary_assist_app_bin_end, UA_TEXT_END_assist, "Assistant", &gapp_assist_k, 0 };
static void i_assist(GWin* w) {
    g_assist_hidden = false;
    if (st_assist.r3 && st_assist.slot >= 0 && uapp_alive(st_assist.slot)) { st_assist.notified = false; return; }       // shown again: same box, same conversation
    if (st_assist.slot >= 0) { uapp_free(st_assist.slot); st_assist.slot = -1; st_assist.r3 = false; }
    r3_init(st_assist, im_assist, w);
}
static void d_assist(GWin* w, int cx, int cy) { r3_draw(st_assist, im_assist, w, cx, cy); }
static bool c_assist(GWin* w, int x, int y) { return r3_click(st_assist, im_assist, w, x, y); }
static bool k_assist(GWin* w, int k) { return r3_key(st_assist, im_assist, w, k); }
static bool t_assist(GWin* w) { return r3_tick(st_assist, im_assist, w); }
static void x_assist(GWin* w) {
    if (st_assist.r3 && st_assist.slot >= 0 && uapp_alive(st_assist.slot)) { g_assist_hidden = true; return; }              // keep the box (hidden)
    r3_close(st_assist, im_assist, w);
}
const GApp gapp_assist = { "Assistant", icon16_notes, 560, 480, i_assist, d_assist, c_assist, 0, 0, k_assist, t_assist, x_assist };
void r3_assist_bg() {                                                  // once a second from the desktop loop
    if (g_assist_hidden && st_assist.r3 && uapp_alive(st_assist.slot)) uapp_event(st_assist.slot, UA_TICK, 0, 0, 0, 0);
    else if (g_assist_hidden) { uapp_free(st_assist.slot); st_assist.slot = -1; st_assist.r3 = false; g_assist_hidden = false; }   // it was stopped while hidden: give the box back
}
static void nofb_draw_assist(GWin*, int cx, int cy) { nofb_draw_t("Assistant", "(4 MB of the 24 MB that the boxes share).", cx, cy); }
R3_APP(taskmgr, "Task Manager", icon16_sysinfo, 480, 360, 1, 0, false)
R3_APP(sysinfo, "System Properties", icon16_sysinfo, 330, 236, 1, 0, false)
R3_APP(control, "Settings", icon16_settings, 640, 440, 1, 0, false)
R3_APP(video, "Video Editor", icon16_notes, 900, 600, 1, 1, 2)
extern volatile unsigned int ticks;
static void r3_beats_pulse() {                                         // 20 times a second while Beats plays: move the play marker and top up the sound
    R3State& s = st_beats;
    if (!s.r3 || !uapp_alive(s.slot) || !uapp_wants_fast(s.slot)) return;
    static unsigned last = 0; if (ticks - last < 5) return; last = ticks;
    gwin_damage_rect(s.cx, s.cy, s.cw, s.ch);
}
static void r3_video_pulse() {                                          // 20 times a second while the editor plays or exports: ask for the next picture
    R3State& s = st_video;
    if (!s.r3 || !uapp_alive(s.slot) || !uapp_wants_fast(s.slot)) return;
    static unsigned last = 0; if (ticks - last < 5) return; last = ticks;
    gwin_damage_rect(s.cx, s.cy, s.cw, s.ch);
}
void code_request_file(const char* p) { scp(st_code.pend, p, 128); }       // called by the Files app: open this file in Code
