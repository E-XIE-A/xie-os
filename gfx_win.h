// XIE pixel window manager + pixel apps: CONTRACT.
#ifndef GFX_WIN_H
#define GFX_WIN_H

enum { GA_CALC = 0, GA_SYSINFO = 1, GA_PAINT = 2, GA_MINES = 3,
       GA_NOTES = 4, GA_FILES = 5, GA_TERMINAL = 6, GA_SNAKE = 7, GA_SETTINGS = 8,   // old text apps, run as windows (gapp_textwin.cpp)
       GA_MEDIA = 9,
       GA_EXPLORER = 10,                    // the Files app (gapp_explorer.cpp); GA_FILES is the old text version
       GA_NOTEPAD = 11, GA_PICTURES = 12, GA_CLOCK = 13, GA_TASKMGR = 14, GA_CONTROL = 15, GA_HELP = 16,
       GA_CODE = 17, GA_IMAGE = 18, GA_VIDEO = 19, GA_BROWSER = 20, GA_ASSIST = 21,   // the new apps: each lives in its own gapp_*.cpp
       GA_BEATS = 22, GA_UNITS = 23, GA_CAL = 24, GA_TODO = 25, GA_PDF = 26, GA_NETMON = 27, GA_COUNT = 28 };

struct GWin;
struct VIcon;
const VIcon* gwin_icon(int app);
void gwin_cycle();                 // Alt+Tab: raise the next window in the taskbar order (restores it if minimised)
const char* gwin_title(int app);   // window title of an app   // the glossy Vista icon of an app (gfx_win.cpp)
struct GApp {
    const char* title;
    const unsigned char* icon16;   // 16x16 palette16 sprite (may be 0)
    int cw, ch;                    // client area size in pixels (inside frame)
    void (*init)(GWin*);           // when opened (may be 0)
    void (*draw)(GWin*, int cx, int cy);                 // draw client area with its top-left at screen (cx,cy) into the back buffer. NO flip.
    bool (*click)(GWin*, int x, int y);                  // left button pressed; x,y relative to client. return true if redraw needed
    bool (*move)(GWin*, int x, int y, bool left_down);   // pointer moved over/dragging in the client (also called while dragging outside, coordinates may be out of range)
    bool (*release)(GWin*, int x, int y);                // left button released
    bool (*key)(GWin*, int key);                         // key codes exactly as read_key() returns (ASCII, 1=?,2=?.. arrows: see kernel.cpp), return true if consumed/redraw
    bool (*tick)(GWin*);                                 // once per second for every open window; return true if redraw needed
    void (*close)(GWin*);                                // when closed (may be 0)
    void (*resize)(GWin*, int cw, int ch);               // the window's client area changed size (only apps listed as resizable get this; may be 0)
};

struct GWin {
    bool open;
    int app;           // GA_*
    int x, y, w, h;    // outer rect on screen (frame included)
    int s[16];         // scratch ints for the app
    int cw, ch;        // client size right now (starts as GApp.cw/ch; changes when the window is maximised or resized)
    bool maxed;        // maximised?
    int rx, ry, rw, rh;// where it goes back to when un-maximised (outer rectangle)
};

// Provided by the apps (each in its own gapp_*.cpp):
extern const GApp gapp_calc;     // gapp_calc.cpp    (winmgr agent)
extern const GApp gapp_sysinfo;  // gapp_sysinfo.cpp (winmgr agent)
extern const GApp gapp_paint;    // gapp_paint.cpp   (paint agent)
extern const GApp gapp_mines;    // gapp_mines.cpp   (mines agent)
void media_fast();               // gapp_media.cpp: called ~every 50 ms while music plays (animation + next song)
extern const GApp gapp_media;    // gapp_media.cpp (Media Player)
void media_request_file(const char* name);   // play a file of the data drive (by file name) in the Media Player
extern const GApp gapp_explorer; // gapp_explorer.cpp (Files)
extern const GApp gapp_beats;    // Beats (gapp_beats.cpp, ring 3 only)
extern const GApp gapp_units;    // Unit Converter (gapp_units.cpp)
extern const GApp gapp_cal;      // Calendar (gapp_cal.cpp)
extern const GApp gapp_todo;     // To-Do (gapp_todo.cpp)
extern const GApp gapp_pdf;      // PDF Reader (gapp_pdf.cpp)
extern const GApp gapp_netmon;   // Network window: connection log + switch (gapp_netmon.cpp)
extern const GApp gapp_code, gapp_image, gapp_video, gapp_browser, gapp_assist;   // Code editor, Photo Lab, Video Editor, Web browser, Assistant
extern const GApp gapp_notepad, gapp_pictures, gapp_clock, gapp_taskmgr, gapp_control, gapp_help;
void notepad_request_file(const char* path);                    // open a text file in Notepad (call gwin_open(GA_NOTEPAD) too)
void pictures_request_file(unsigned int dir, const char* name, const char* dirpath); // show a picture (folder cluster, file name, folder path)
extern const GApp gapp_notes, gapp_files, gapp_terminal, gapp_snake, gapp_settings;   // gapp_textwin.cpp

// Provided by the window manager (gfx_win.cpp, winmgr agent). All coordinates are screen pixels.
void gwin_open(int app);                    // opens (or focuses) the single window of that app, cascaded position
void gwin_close(int app);
void gwin_draw_all();                       // draws all open windows back-to-front into the back buffer (no flip)
bool gwin_click(int mx, int my);            // left button pressed. Returns true if a window consumed it (focus, title drag start, close/min, client)
bool gwin_move(int mx, int my, bool left_down);  // drag handling / forwards moves. returns true if redraw needed
bool gwin_release(int mx, int my);
bool gwin_key(int key);                     // key to the FRONT window; true if consumed
bool gwin_tick();                           // call about once per second; true if redraw needed
int  gwin_count();                          // number of open windows (for taskbar buttons), ordered by open time
int  gwin_app_at(int i);                    // GA_* of the i-th open window
bool gwin_is_front(int i);
void gwin_focus(int i);                     // taskbar button click: focus (or minimize if already front)
bool gwin_hit(int mx, int my);              // is the point on any visible window (so desktop icons ignore it)
// Dirty rectangles (additive): the window manager records which screen areas changed; the shell repaints only those.
void gwin_damage_rect(int x, int y, int w, int h);   // mark a screen rectangle as needing repaint (clamped to the screen, merged with others)
void gwin_damage_all();                              // the whole screen needs repainting
bool gwin_has_damage();                              // is anything marked?
bool gwin_take_damage(int* x, int* y, int* w, int* h);   // pops one dirty rectangle (call in a loop until false)
void gwin_damage_text_windows();                     // mark all open text-app windows (GA_NOTES..GA_SETTINGS) dirty
// Windows minimized via their [_] button stay in the taskbar but are not drawn.

#endif
