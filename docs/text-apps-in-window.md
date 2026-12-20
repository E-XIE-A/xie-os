# textemu: running the old text apps inside the pixel screen

## The big idea
The old apps (Notes, Files, Terminal, Snake, Settings...) write letters straight into video memory at address 0xB8000 (80 columns x 25 rows, 2 bytes per cell: the low byte is the character, the high byte is the colour). In pixel mode that memory is not shown any more. So we trick the apps: `Terminal.screen` now points at an ordinary array in RAM (a "shadow screen"). A new function (the renderer) looks at that array about 100 times a second and paints any cell that changed as an 8x16-pixel letter into a window drawn on the pixel screen. The apps never notice.

## kernel.cpp changes (made by patch.py)
- `volatile unsigned short* text_buf = (volatile unsigned short*)0xb8000;` : a pointer that says "where is the text screen". `volatile` tells the compiler the memory can change behind its back, so it must always really read/write it. By default it is the real VGA memory.
- `bool gfx_text_active` : true only while a text app is shown in the pixel window.
- `void text_setup()` : `if (gfx_ok) text_buf = gfx_text_shadow;` If pixel mode started, redirect text_buf to the RAM array. If not, do nothing (text mode works as before). Must be called BEFORE `term.init()`.
- Every place that wrote `(volatile unsigned short*)0xb8000` (Terminal::init, draw_clock, the three task_* functions, killing a task) now uses `text_buf`.
- `gfx_text_caret_row/col/on` : where the blinking caret should be. `Terminal::update_cursor()` stores row and col; `hide_cursor()` sets "on" to false; `show_cursor()` sets it to true.
- `mouse_released` : set to true in `mouse_handler` when the left button goes from down to up (`!left && mouse_prev_left`). `read_key()` returns code 8 once for it (checked after the click code 5, before the move code 6). Note: 8 is also the Backspace character; the mouse code only appears while `mouse_listening` is true, and the current callers ignore unknown codes.
- `text_col()` / `text_row()` : which text cell the mouse is over. In pixel mode: `(mouse_x - gfx_text_x) / 8` and `(mouse_y - gfx_text_y) / 16` (the window's client origin; -1 if left/above it). In text mode: `mouse_x / 9`, `mouse_y / 16`, as before. All old `mouse_x / 9` and `mouse_y / 16` now call these.
- `pointer_update()` : in pixel mode it only remembers row/col and does NOT paint the red cell (the pixel arrow is the pointer).
- `gfx_text_pump()` is called from the top of each `read_key()` loop, `wait_ticks()`, `boot_wait()` and the Snake game loop, but only if `gfx_text_active`, so the screen keeps updating while apps wait.
- `open_app()` : calls `gfx_text_begin(app_names[app])` first and `gfx_text_end()` last when `gfx_ok`.

## gfx_text.cpp, function by function
- `gfx_text_shadow[2000]` : the RAM text screen. `last_cells[2000]` : what is currently painted, to find differences.
- `vga_rgb[16]` : the standard 16 VGA colours as 0xRRGGBB numbers. A cell's colour byte is split: low 4 bits = text colour, high 4 bits = background.
- `gfx_text_begin(title)` : draws the window: grey face, raised 3D edge, blue gradient title bar, title text, a decorative close box, a sunken edge, then a black 640x400 client area. It stores the client's top-left in `gfx_text_x/y`, flags every cell as dirty (`force_all`), and turns `gfx_text_active` on. The window is 648x432, centred horizontally and vertically in the area above the 28 px taskbar.
- `gfx_text_end()` : turns `gfx_text_active` off.
- `draw_cell(r, c)` : reads one cell, picks fg/bg colours, calls `gfx_char` at pixel (x + c*8, y + r*16), remembers it as drawn.
- `gfx_text_pump()` : returns at once if inactive or if it already ran this tick. Otherwise it decides whether the caret is visible (caret_on and the half-second blink `(ticks/50)%2`), loops over all 2000 cells redrawing the changed ones (plus the old and new caret cells), tracks the smallest rectangle (min/max row and column) that changed, draws the caret as a 2-pixel underline in the cell's text colour, calls `gfx_flip_rect` for just that rectangle, and finally `gfx_cursor_set(mouse_x, mouse_y)` so the arrow follows the mouse.

## How to run / test
`python3 patch.py ../../base2/kernel.cpp kernel.cpp` makes the patched kernel. Copy kernel.cpp, gfx_text.cpp, gfx_text.h and gfx.cpp into a build folder and run `bash build.sh` (it compiles every gfx*.cpp automatically), then boot os.img in QEMU.
