# Making XIE run smoother (agent `perf`)

## Measured results (QEMU TCG, same machine, `ticks` = 1/100 s; Paint+Minesweeper+Calculator open)
| what | before | after |
|---|---|---|
| (i) one full repaint + flip | 2.65 ticks (26 ms) | 0.55 ticks |
| flip alone (full 800x600 to screen) | 1.95 ticks | 0.35 ticks |
| (ii) one drag step of the Paint window (repaint + flip) | 2.59 ticks | 0.23 ticks (11x faster) |
| (iii) 40-step drag of Paint, total | 100-109 ticks | 8-10 ticks |
| (iv) boot splash length | 329 ticks | 325 ticks (fixed waits dominate); first desktop paint 4 -> 1 ticks |
After the change the drag cost is so small that the new 2-tick minimum repaint interval (see 4) is what limits the frame rate.
Screenshots: `screenshots/before` vs `screenshots/after` (22 scenes) are pixel-identical (PIL `ImageChops.difference`, clock digits masked): `screenshots/cmp1.txt`, `cmp2.txt`.

## 1. Compiler flags (`build.sh`)
`gfx*.cpp` and `gapp*.cpp` are now built with `-O2` (kernel.cpp and the tiny user programs stay `-O0`). Extra flags keep optimised code safe:
* `-fno-builtin`, `-fno-tree-loop-distribute-patterns`: the compiler may not turn loops into `memset`/`memcpy` calls or assume what they do. Our `memcpy/memset/memmove` in gfx.cpp are inline-assembly only (no C loop inside) so they can never call themselves; checked in the disassembly.
* `-fno-strict-aliasing -fwrapv -fno-delete-null-pointer-checks`: forgiving rules for pointer casts, integer overflow and null checks.
* `-mno-sse -mno-mmx -mno-sse2 -fno-tree-vectorize`: the compiler never emits SSE (the kernel never enabled it). Only our hand-written asm uses SSE (see 2).
Note for the lead: this also compiles textwin's `gfx_text.cpp`, `gfx_task.cpp`, `gapp_textwin.cpp` at -O2 (they must not rely on undefined behaviour).

## 2. Faster drawing (`gfx.cpp`; public API unchanged, additions in gfx.h)
* **SSE copy/fill** (`gfxi_enable_sse`, `gfxi_copy_words`, `gfxi_fill_words`). `gfx_init` asks the CPU (`cpuid`) whether it has SSE and, if so, sets the control-register bits that allow it (CR0.EM=0, CR0.MP=1, CR4.OSFXSR, CR4.OSXMMEXCPT). `movdqu` moves 16 bytes (4 pixels) per instruction instead of 4 bytes, which made the flip about 6x faster (the screen memory is by far the most expensive thing to write). Loops do 8 pixels per round, the leftover 0-7 pixels use `rep movsl`/`rep stosl`. No SSE CPU -> automatic fallback.
* `gfx_fill`: clipping computed once, then one fast span per row; widths <= 3 (vertical lines) use a plain loop because `rep` has start-up cost.
* `gfx_gradient_h`: the colour depends only on the column, so it is computed once per visible column into a one-row buffer, then that row is copied down. Before: a colour mix per column and a 1-pixel-wide fill each.
* `gfx_gradient_v`: only the visible rows are mixed.
* `gfx_char/gfx_text`: glyph drawn with a row loop; if the whole 8 pixels are inside the clip, a straight-line path writes them with no per-pixel clip tests; empty glyph rows are skipped; a text line outside the clip is rejected at once.
* `gfx_sprite`: clip range computed once per sprite, inner loop only tests for transparent.
* `gfx_bevel`: rejected immediately when outside the clip. `gfx_flip_rect`: full-width rectangles are one single copy. Cursor arrow is stored as two bit masks per row (built in `gfx_init`).
* **Base clip** (new, additive): `gfx_set_base_clip / gfx_reset_base_clip / gfx_get_base_clip`. The desktop sets the base clip to the rectangle being repainted; `gfx_clip()` can only shrink inside it and `gfx_noclip()` returns to it. So even apps that call `gfx_noclip()` (Paint does) can never draw outside the dirty rectangle.

## 3. Dirty rectangles
**`gfx_win.cpp`** keeps a list of up to 6 "damaged" rectangles (`gwin_damage_rect`). Overlapping/neighbouring ones merge when the box around both is not bigger than the two together; if the list fills up it collapses to one box. API (in `gfx_win.h`, additive): `gwin_damage_rect`, `gwin_damage_all`, `gwin_has_damage`, `gwin_take_damage(x,y,w,h)` (hands out ONE rectangle per call, call until false), `gwin_damage_text_windows()`.
What marks damage: dragging (old + new window rectangle), raising/focusing (window rectangle + title bars of the old and new front window + taskbar), minimise/close/open (window + taskbar), app callbacks that return true (click/move/release/key/tick: that window's client area), `gwin_tick` (only windows whose `tick` returned true). `gwin_draw_all` skips windows that do not touch the repaint rectangle.
**`gfx_shell.cpp`**: `paint_region(x,y,w,h)` sets the base clip, draws wallpaper, icons, windows, taskbar, Start menu (each only if it touches the rectangle) and flips only that rectangle. `flush_paint()` takes all damaged rectangles; if together they exceed 60% of the screen it does one full repaint. Event handlers now only *mark* what changed:
* icon selection: the two icon cells; Start menu open/close: menu rectangle + Start button; menu highlight (mouse or keys): only the two menu entries are redrawn;
* once a second: the clock is re-read, and only if the text changed the tray is repainted; `gwin_tick` damages only windows that ask; text-app dirtiness (`textwin_take_dirty()`) damages only the open text windows (not the desktop);
* the old "wake once per second" test `ticks - last >= 100` was replaced by "`ticks/100` changed", because faster wake-ups during a drag could otherwise skip a second.
* `request_full_repaint()` (declared in gfx_shell.h) marks everything dirty (used after text apps, dialogs, restart prompt).

## 4. Mouse coalescing and rate limit
The kernel keeps a single `mouse_moved` flag plus the latest `mouse_x/y`, so there is no event backlog: after a slow repaint the next read gets one event with the newest position. On top of that `flush_paint(false)` (mouse moves and timer wake-ups) paints at most every 2 ticks (20 ms); if a repaint is waiting, the loop asks `read_key` to wake after 1 tick (`wake_every_ticks = 1`) so the last position is never left unpainted. Clicks, releases and keys repaint immediately. The mouse arrow itself moves immediately (`gfx_cursor_set`), independent of the repaint; the flip redraws it when it lies inside the flipped rectangle, so no trails/ghosts (checked mid-drag and after dropping, window A over B and back).

## Line-by-line notes for the new code are in the comments of the source files
(each new function has a comment explaining what it does and why; the key ideas are the ones above).

## Not done / ideas
* Paint's brush strokes still repaint the whole Paint client (0.25 tick); a stroke-only damage rectangle needs a small change in gapp_paint.cpp (`gwin_damage_rect` with the stroke's box, return false). Left alone (fast enough).
* Text windows: `gwin_damage_text_windows()` repaints all open text windows when any is dirty. If textwin can say WHICH window is dirty, add `gwin_damage_app(app)` (easy: `dmg_win(app)` is already in gfx_win.cpp).
