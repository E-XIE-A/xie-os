// XIE pixel desktop shell (Windows 2000 look). Never returns.
#ifndef GFX_SHELL_H
#define GFX_SHELL_H
class Terminal;
void gfx_shell_main(Terminal& term);
void request_full_repaint();   // mark the whole screen dirty (the next loop pass repaints everything)
#endif
