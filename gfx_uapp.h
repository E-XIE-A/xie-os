// gfx_uapp.h - the kernel side of the ring 3 app boxes (see ua.h for the idea and the memory map).
// Several apps can run at once: each gets its own box (slot). Ask for a free one with uapp_alloc(), give it back with uapp_free().
#ifndef GFX_UAPP_H
#define GFX_UAPP_H
bool uapp_ready();                                         // this machine can run app boxes (PAE + NX tables built, enough RAM)
int  uapp_alloc(int span);                                 // a free box (0..5; span 2 or 4 = that many boxes in a row, 8 / 16 MB), or -1: the caller uses the old in-kernel version of the app
void uapp_free(int slot);
bool uapp_start(int slot, const unsigned char* image, unsigned int size, unsigned int text_end);   // fresh box: wipe it, copy the app in, run UA_INIT. false = failed
int  uapp_event(int slot, unsigned int cmd, int a0, int a1, int a2, int a3);  // send an event. returns the app's answer (1 = redraw), or -1 if the app was stopped
bool uapp_open_path(int slot, const char* path);           // UA_OPEN with a file name
bool uapp_draw(int slot, int cx, int cy, int cw, int ch);  // asks the app to draw, then draws its commands (checked) with the client area at screen (cx,cy)
bool uapp_alive(int slot);
const char* uapp_why(int slot);                            // why the app was stopped (when !uapp_alive())
void uapp_stop(int slot);
#endif
bool uapp_wants_fast(int slot);                          // the app asked to be redrawn about 20 times a second (it is playing or exporting)
void uapp_sys_pump();                                    // do the window opens / closes that apps asked for (called from the desktop's timer loop)
