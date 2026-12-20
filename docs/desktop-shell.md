# gfx_shell.cpp: the pixel desktop (explained for a beginner)

The file draws the whole desktop and runs the main loop. Its only public function is `gfx_shell_main(Terminal& term)`, which never returns.

## Top of the file
- `#include "gfx.h"` etc. paste in the contract headers so the compiler knows the drawing, window and sprite functions.
- `extern volatile unsigned int ticks;` says "this variable lives in kernel.cpp, I only borrow it". `volatile` tells the compiler the value changes behind its back (interrupts), so it must re-read it every time.
- `sh_inb` / `sh_outb` are tiny functions with inline assembly: `inb` reads one byte from a hardware port, `outb` writes one. `static` means "private to this file".
- `#define NAME value` makes a named constant (TB_Y = 572 is the taskbar's top row).

## Tables
- `icon_label[]`, `icon_action[]`: parallel arrays, entry i describes desktop icon i. Action numbers: 0..5 text apps, 100+GA_xxx pixel windows, 200 restart, 201 shut down.
- `icon_sprite(i)`: a `switch` returns which 32x32 picture belongs to icon i.
- `icon_x/icon_y`: icons go in two columns of five: column = i/5, row = i%5 (`/` is integer division, `%` the remainder).
- `menu_label[]`/`menu_action[]`/`menu_icon()`: same idea for the Start menu; a label of `0` (null pointer) means "separator line".
- `menu_height`, `menu_top`, `menu_entry_y`, `menu_hit`: add up row heights (24 px item, 8 px separator) to find where each row is, and which row the mouse is over (-1 = none).

## Clock
`cmos_read(reg)` writes the register number to port 0x70 and reads the value from 0x71. `update_clock()` waits until the "update in progress" bit (register 0x0A bit 7) is clear, reads hours (reg 4) and minutes (reg 2), converts from BCD (each hex digit is a decimal digit, bit 2 of register 0x0B tells which mode) with `(h & 0x0F) + (h >> 4) * 10`, then converts to 12-hour AM/PM. `clock_string` writes text like `9:05 AM` into a char array by hand (no printf exists).

## Drawing
- `draw_desktop`: fills the wallpaper, then for each icon draws the sprite and its label; a black copy 1 px lower makes the shadow. The selected icon gets a navy box and a dotted outline (`draw_dotted` plots every second pixel).
- `draw_taskbar`: grey bar with a white top line, the Start button (bevel sunken while the menu is open, contents shifted 1 px), a separator, three quick-launch icons, one button per open window (`gwin_count`, `gwin_app_at`, front one sunken and bold), and a sunken tray with a speaker drawn from lines and the clock. Window titles are cut to fit the button.
- `draw_menu`: raised frame, a blue gradient banner with the OS name written one letter per row from the bottom, then each row (highlighted in navy when it is the current one).
- `paint_all`: desktop, then windows, then taskbar, then menu (back to front). `refresh` paints and calls `gfx_flip()` to show it.

## Actions
`do_power(mode)` opens the shutdown dialog; result 0 shows the shutdown screen and powers off, 1 shows the restart screen and reboots, -1 does nothing. `do_action` starts a text app via `open_app` (it waits until the app ends), opens a pixel window via `gwin_open`, or calls `do_power`.

## The main loop
`gfx_shell_main` repeats forever: repaint, then wait for events with `read_key()` until something needs a repaint. Key codes: 5 = mouse press, 6 = mouse moved, 7 = one-second tick, 8 = mouse release, anything else is a keyboard key.
- Move: only the cheap cursor update; if the menu is open only the menu rectangle is redrawn; otherwise the window manager gets `gwin_move` for dragging.
- Press: with the menu open, a click on a row launches it, elsewhere closes it. On the taskbar: Start toggles the menu, quick-launch icons open apps, window buttons call `gwin_focus`. If the click is on a window (`gwin_hit`) the window manager gets `gwin_click`; otherwise it is an icon click: first click selects, a second click on the same icon within 50 ticks (half a second) opens it.
- Keys: menu open: Up/Down/Enter/Esc. Otherwise keys go to the front window first; unused keys do: S or Tab opens the menu, R restarts (old behaviour), arrows move the icon selection, Enter opens it.
- Second tick: update the clock, `gwin_tick()`, repaint.

## How to run
Build with `bash build.sh` (it compiles every gfx*.cpp automatically), boot it in QEMU (`qemu-system-x86_64 -drive format=raw,file=os.img,if=ide,index=0 -drive format=raw,file=disk.img,if=ide,index=1 -vga std`). In kmain, after `init_interrupts()`, call `gfx_init()` and if true `gfx_shell_main(term);`.
