// ring 3 version of gfx_win.h: only what an app itself needs (the window contract). The window manager stays in the kernel.
#ifndef GFX_WIN_H
#define GFX_WIN_H
enum { GA_CALC = 0, GA_SYSINFO = 1, GA_PAINT = 2, GA_MINES = 3, GA_NOTES = 4, GA_FILES = 5, GA_TERMINAL = 6, GA_SNAKE = 7, GA_SETTINGS = 8,
       GA_MEDIA = 9, GA_EXPLORER = 10, GA_NOTEPAD = 11, GA_PICTURES = 12, GA_CLOCK = 13, GA_TASKMGR = 14, GA_CONTROL = 15, GA_HELP = 16,
       GA_CODE = 17, GA_IMAGE = 18, GA_VIDEO = 19, GA_BROWSER = 20, GA_ASSIST = 21, GA_BEATS = 22, GA_COUNT = 23 };
struct GWin;
struct GApp {
    const char* title; const unsigned char* icon16; int cw, ch;
    void (*init)(GWin*); void (*draw)(GWin*, int cx, int cy); bool (*click)(GWin*, int x, int y);
    bool (*move)(GWin*, int x, int y, bool left_down); bool (*release)(GWin*, int x, int y); bool (*key)(GWin*, int key);
    bool (*tick)(GWin*); void (*close)(GWin*); void (*resize)(GWin*, int cw, int ch);
};
struct GWin { bool open; int app; int x, y, w, h; int s[16]; int cw, ch; bool maxed; int rx, ry, rw, rh; };
extern const GApp gapp_calc, gapp_sysinfo, gapp_paint, gapp_mines, gapp_clock, gapp_help, gapp_pictures, gapp_code, gapp_image, gapp_video, gapp_media, gapp_explorer, gapp_taskmgr, gapp_control, gapp_assist, gapp_beats, gapp_pdf, gapp_units, gapp_cal, gapp_todo;   // (so they get external linkage: uapp_app.cpp finds them)
#include "uapp_rt.h"
void shell_datetime(int* y, int* mo, int* d, int* h24, int* mi, int* s);
#endif
