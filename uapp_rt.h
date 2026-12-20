// uapp_rt.h - what a ring 3 app can use: draw commands (the kernel does the drawing), file calls, and a few helpers.
// The app has NO access to the screen, the disk, ports or other memory. Compare ua.h.
#ifndef UAPP_RT_H
#define UAPP_RT_H
#include "ua.h"

#define UA_MAILBOX ((UaMail*)UA_MAIL)

// the app must provide this: handle one event, return 1 if the window needs a redraw
int ua_event(unsigned int cmd);

// ---- drawing: coordinates are relative to the window's client area. Nothing is drawn until the kernel runs the commands ----
void ua_begin_draw();                                                   // start a new list of commands (done by the runtime before ua_event(UA_DRAW))
void gfx_fill(int x, int y, int w, int h, unsigned int c);
void gfx_rect(int x, int y, int w, int h, unsigned int c);
void gfx_hline(int x, int y, int w, unsigned int c);
void gfx_gradient_v(int x, int y, int w, int h, unsigned int c0, unsigned int c1);
void gfx_char(int x, int y, unsigned char ch, unsigned int fg, long bg);
void gfx_text(int x, int y, const char* s, unsigned int fg, long bg);
int  gfx_text_width(const char* s);
void gfx_clip(int x, int y, int w, int h);
void gfx_noclip();
void gfx_pixel(int x, int y, unsigned int c);
void gfx_vline(int x, int y, int h, unsigned int c);
void gfx_bevel(int x, int y, int w, int h, int style);
void gfx_gradient_h(int x, int y, int w, int h, unsigned int c0, unsigned int c1);
void gfx_text_bold(int x, int y, const char* s, unsigned int fg, long bg);
void gfx_blend(int x, int y, int w, int h, unsigned int c, int a);
void gfx_blend_gv(int x, int y, int w, int h, unsigned int c0, unsigned int c1, int a0, int a1, int top_r, int bot_r);
void gfx_sprite(int x, int y, const unsigned char* px, int w, int h);                 // px must be inside the app (constants or variables)
void gfx_sprite_scaled(int x, int y, const unsigned char* px, int w, int h, int scale);
void gfx_icon(int x, int y, const unsigned int* pal, const unsigned char* px, int w, int h);
void gfx_blit_scaled(int dx, int dy, int dw, int dh, const unsigned int* src, int sw, int sh, int sstride);
void gfx_char_scaled(int x, int y, unsigned char ch, unsigned int fg, int s);
unsigned int gfx_mix(unsigned int a, unsigned int b, int t256);

// ---- files (the kernel checks the name and the sizes; a folder that is missing is made on write) ----
void u_clip_set(const char* text, int len);                              // shared clipboard (all apps, text, up to 4096 bytes)
int  u_clip_get(char* dst, int room);                                   // bytes copied (0 = empty)
bool u_drive_ok();
int  u_file_size(const char* path);                                     // size, -1 = not found, -2 = folder
int  u_file_read(const char* path, void* dst, int room);                // bytes read, or -1
bool u_file_write(const char* path, const void* src, int len);

// more file calls (all checked by the kernel; names are absolute paths, nothing under /System, never "/" for delete/rename/move)
struct UaDirEnt;
bool u_wbegin(const char* path);          // write a file piece by piece: begin, data (any number of times), end
bool u_wdata(const void* d, unsigned int n);
bool u_wend();
bool u_wpatch(const void* d512);                  // after u_wend: replace the first 512 bytes of that file
void u_fast(bool on);                             // ask for about 20 redraws a second while playing / exporting
void u_feed_reset(unsigned start);                // sound made by the app (see ua.h UAA_FEED_*)
int  u_feed_push(const void* d, unsigned n);
int  u_feed_begin(unsigned rate, unsigned chans, unsigned total);
unsigned u_feed_end();
unsigned u_feed_req();
// the small system apps (Settings, Task Manager, System Properties)
const UaSys* u_sys();                       // a fresh snapshot of the machine state
int  u_win_count();
const UaSysWin* u_win_at(int i);            // 0 when i is out of range
void u_win_close(int app);
void u_win_min(int app);
void u_win_open(int app);                   // open or focus that app's window (not for opening a file: see gwin_open)
bool u_set_aname(const char* n);
void u_set_look(int dark); void u_set_tz(int minutes_east, int dst); void u_set_volume(int v); void u_set_mouse(int v); void u_set_wallpaper(int p);
bool u_set_time(int y, int mo, int d, int h, int mi);
void u_beep(int hz, int cs);
void gwin_damage_rect(int x, int y, int w, int h);
void gwin_damage_all();
int  u_file_list(const char* path, UaDirEnt* out, int n, int skip);     // entries written, or -1
int  u_file_read_at(const char* path, void* dst, int room, int offset); // bytes read, or -1
bool u_mkdir(const char* path);
bool u_delete(const char* path);
bool u_rename(const char* path, const char* new_name);
bool u_move(const char* path, const char* into_folder);
bool u_copy(const char* path, const char* copy_path);
int  u_drive_info(int what);                                            // 0 free KB, 1 total KB
const char* u_drive_label();
bool u_wallpaper(const unsigned int* px, int w, int h, int stride, const char* path);

void notepad_request_file(const char* path);
void code_request_file(const char* path);
void media_request_file(const char* name);
void pictures_request_file(unsigned int dir, const char* name, const char* dirpath);
void gwin_open(int app);

// keyboard modifiers of the last event, and a small heap for big buffers (inside the app's own box)
extern bool shift_held, ctrl_held;
void* kmalloc(unsigned int size);
void kfree(void* p);
#endif
