# gapp_paint.cpp explained (for a beginner)

Paint is one window "app". The window manager owns the frame and title bar; this file only supplies a `GApp` record
(a bundle of function pointers) at the bottom: `gapp_paint`. The manager calls `p_draw`, `p_click`, `p_move`, `p_release`, `p_key`.
All coordinates handed to us are relative to the client area (top-left of the window's inside = 0,0).

## Constants and the colour table
- `#define CW 330` etc. give names to numbers. CW/CH is the canvas size; CANVAS_X/Y where it sits inside the window (59,5, one pixel
  inside the 1px sunken border); TOOL_*, PAL_*, FG_*, CLR_* are positions of the toolbox, palette, colour box and Clear button.
- `enum { T_PENCIL = 0, T_BRUSH, ... }` numbers the 8 tools 0..7 (each next name is previous + 1). T_COUNT = 8 is the count.
- `pal28[28]` is the colour table: entries 0..15 are the classic 16 colours, 16..27 are extra shades. The canvas stores only an
  index (0..27), one byte per pixel, and we look the real RGB up in this table. Index 15 is white (the paper colour).

## State (static globals)
`canvas[CW*CH]` holds the picture. `stack_buf` is the flood-fill work list. `tool` and `fg` are the current tool and colour.
`drawing` is true while the mouse button is held after a press on the canvas. `last_x/last_y` are the previous drag point,
`start_x/start_y` where the drag began, `cur_x/cur_y` the latest point (used for the rubber band). `hover_x/hover_y` feed the status
line (-1 means "pointer not over canvas"). `org_x/org_y` remember the canvas's screen position so previews can draw on screen.

## Helper functions
- `clear_canvas()`: loop over every pixel and set 15 (white).
- `ensure()`: first-use setup, because the canvas array starts as zeros (black). Runs once (`inited`).
- `clampi(v, lo, hi)`: keeps v within lo..hi. `absi(v)`: absolute value.
- `put(x, y, size, off, col, preview)`: stamps a size x size square whose top-left is (x-off, y-off). Two nested loops go over the
  square; any pixel outside the canvas is skipped (`continue`) = clipping. If `preview` it is drawn on the screen with `gfx_pixel`,
  otherwise it is stored in `canvas`. Pencil = 1x1, brush = 3x3, eraser = 6x6 white.
- `line_do(...)`: Bresenham's line algorithm, integer only. `dx`,`dy` are the distances (dy is stored negative), `sx`,`sy` the step
  direction, `err` the running error. Each step calls `put`, then moves in x and/or y depending on `err`. Because every pixel between two
  mouse positions is visited, fast mouse movement leaves no gaps. The `n < 4000` loop limit is a safety net so a bug can never hang.
- `rect_do(...)`: swaps corners so x0<=x1, y0<=y1, then draws an outline (only edge pixels) or a filled box. In preview mode it uses
  `gfx_hline/vline/fill` which is much faster than pixel by pixel.
- `flood_fill(sx, sy, newc)`: the bucket. Remember the colour under the click (`oldc`); if equal to the new colour do nothing.
  Otherwise push the start onto `stack_buf`, and repeat: pop a point, extend left and right while the colour is still `oldc`
  (that is one horizontal run), paint the run, then look at the row above and below; each stretch of matching pixels there gets
  ONE seed pushed. No recursion; the stack is limited to STACK_MAX entries (extra seeds are simply dropped, so it can never overflow).
- `diag` and `glyph`: draw the little tool pictures with lines and rectangles. `glyph(t, bx, by)` draws tool t in a button at bx,by.
- `int_text`: turns a number into digits (collects digits backwards into `tmp`, then reverses them into `out`).

## Callbacks
- `p_init`: window opened: reset state.
- `p_draw(w, cx, cy)`: repaints everything from state every call. Order: grey face; the 8 tool buttons (the selected one is sunken and
  its glyph shifted 1px); the canvas frame; the canvas drawn row by row as runs of equal colour (the `while` finds how far the same
  index continues `x2`, then one `gfx_fill` for the whole run, so a blank canvas costs 250 calls, not 82,500); the rubber-band preview
  (clipped to the canvas with `gfx_clip`); the colour box and 28 palette swatches (the selected one gets an inner frame); the Clear
  button; the status bar with the tool name and `x, y`.
- `p_click`: checks which area (toolbox, palette, Clear, canvas) the point is in. Toolbox index = row*2 + column. On canvas, begin a
  stroke: pencil/brush/eraser stamp immediately and set `drawing`; fill runs at once; picker copies the colour under the pointer;
  line/rect only record the start. Returns true = "redraw please".
- `p_move`: updates the hover position. If dragging, pencil/brush/eraser draw a Bresenham line from the last point to the new one;
  shapes just update `cur_x/cur_y` so `p_draw` shows the rubber band. Points outside the canvas are clamped to its edge. If the button
  is no longer down while `drawing` is set, we stop (a missed release).
- `p_release`: commits the line or rectangle into the canvas and ends the drag.
- `p_key`: 'c' clears; '1'..'8' choose tool (`key - '1'` turns the character into 0..7).

## How to test it
Build with the XIE build.sh (it compiles every gapp*.cpp), then open the Paint window from the desktop. Drag on the white area,
click a colour first, try each tool; press `c` to clear.
