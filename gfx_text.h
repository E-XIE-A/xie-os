// XIE text-mode emulation inside the pixel screen: the 80x25 text screens of the text apps are drawn by gfx_text_render().
#ifndef GFX_TEXT_H
#define GFX_TEXT_H

extern volatile unsigned short gfx_text_shadow[80 * 25];  // "sink" text screen: kernel text_buf points here while no text app runs
extern int gfx_text_x, gfx_text_y;                        // pixel position of the 640x400 client area of the RUNNING text app (top-left of cell 0,0)
extern int gfx_text_caret_row, gfx_text_caret_col;        // set by Terminal::update_cursor() (swapped per app by gfx_task.cpp)
extern bool gfx_text_caret_on;                            // set by hide_cursor()/show_cursor()
extern bool gfx_text_active;                              // defined in kernel.cpp; true while a text app coroutine runs

// Draw one 80x25 screen (low byte = CP437 char, high byte = VGA attribute) with its top-left at pixel (cx,cy) into the back buffer. No flip.
void gfx_text_render(const unsigned short* cells, int cx, int cy, bool show_caret, int caret_row, int caret_col);
void gfx_text_pump();                                     // kept only so the old text-mode code links; does nothing

#endif
