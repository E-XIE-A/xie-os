# Window manager, Calculator and System Info explained (beginner level)

## Big idea
Each app is described by a `GApp` struct: a title, an icon, a client size and a list of function pointers (draw, click, key, ...). A function pointer is just "the address of a function I can call later". The window manager (`gfx_win.cpp`) owns the frames and calls the app's functions when something happens. If an app leaves one pointer as 0, the manager skips it.

## gfx_win.cpp
- `static`: the name is private to this file. `const GApp* const apps[GA_COUNT] = {&gapp_calc, ...}`: a fixed table of pointers to the four apps, indexed by GA_CALC.. etc.
- `wins[]`: one `GWin` slot per app (single instance). `minimized[]`: flag per app. `zlist` is the stacking order (last = in front); `olist` is the order windows were opened (taskbar order). `zn` and `on_` count how many entries are used.
- `list_remove(list, n, app)`: copies every entry except `app` down over the list, then shrinks `n`. The `int& n` means "n is passed by reference": changing it changes the caller's variable.
- `raise_win`: remove the app from `zlist`, then append it at the end (front).
- `front_app`: walks `zlist` from the end and returns the first window that is not minimized.
- `inside(px,py,x,y,w,h)`: is a point inside a rectangle.
- `app_at_point`: topmost visible window under the point (walks back to front in reverse).
- `btn_*_pos`: where the 16x14 title buttons sit (measured from the window's right edge).
- `draw_frame`: fills the face colour, draws a raised bevel, the gradient title bar (navy if active, grey if not), the icon, bold title text (clipped so it cannot run under the buttons) and the three buttons. The X is drawn with pixels along two diagonals, 2 px thick. Maximize is drawn greyed and does nothing.
- `gwin_open`: if already open, un-minimize and raise. Otherwise fill in the slot: size = client size + frame (8 wide, 28 high: 4 border + 20 title + 4 border), cascade position `90+28*n, 50+28*n` where `n = open count % 8`, clamp onto the screen, zero the scratch ints, add to both lists, call the app's `init`.
- `close_win` / `gwin_close`: call the app's `close`, mark not open, remove from lists, cancel drag/capture if it was involved.
- `gwin_draw_all`: back to front: draw frame, then set a clip rectangle on the client area and call the app's `draw` (so apps can never paint outside their window), then `gfx_noclip`.
- `gwin_click`: find the window, raise it, then test close, minimize, maximize (ignored), title bar (starts a drag: we remember where inside the window you grabbed it), and finally the client (sets `capture_app` so later mouse moves go to that app even outside it, then calls `click` with coordinates relative to the client's top-left).
- `gwin_move`: while dragging, new position = pointer - grab offset, clamped so 70 px of the title stays on screen and the window stays above the taskbar (y=572). Otherwise forwards to the capturing app, or to the front window if the pointer is over its client.
- `gwin_release`: ends dragging and capture, tells the app.
- `gwin_key`: sends the key to the front window. `gwin_tick`: calls every open window's `tick` (even minimized ones).
- `gwin_count/app_at/is_front/focus/hit`: taskbar helpers. `gwin_focus` restores a minimized window, minimizes the front one, or raises a background one.

## gapp_calc.cpp
- State lives in the window's `s[]` array through named slots (`#define S_VAL 0` ...): value shown, left operand, pending operator, "next digit starts a new number" flag, error flag, pressed button, grabbed button.
- `labels[17]` holds button texts; index = row*4+col, index 16 is the wide `=`. `btn_rect` gives a button's rectangle; `btn_at` finds the button under a point.
- `apply` does one arithmetic step using `unsigned int` for + - * so overflow wraps instead of being undefined. Division by zero sets the error flag; dividing by -1 is special-cased because the CPU crashes on INT_MIN / -1.
- `do_digit`, `do_op`, `do_equals`, `press`: the calculator logic. Pressing two operators in a row just replaces the operator.
- `num_to_str`: converts an int to text by collecting digits from the last to the first, then reversing.
- `calc_draw`: white sunken display (right aligned bold text) and the button grid; a pressed button is drawn sunken with its label shifted 1 px.
- Mouse: `click` remembers the button, `move` keeps it drawn pressed only while the pointer stays on it, `release` performs the action if still over the same button (like real Windows). `key` handles digits, + - * /, Enter/=, c/C/Esc, Backspace.

## gapp_sysinfo.cpp
- Copies of `struct Block` and `struct File` from kernel.cpp plus `extern` lines, so this file can read the heap list and file table that live in the kernel. Fields must match exactly.
- `put_num`/`put_str` build text into a buffer without any library.
- `group` draws an etched box with a label on a face-coloured patch that interrupts the top line. `row` draws a label and a value.
- `sys_draw`: header band with the computer icon, then rows: system name, display, uptime (h:mm:ss or m:ss from `ticks/100`), heap used/free in KB (walk the Block list adding sizes, as the old window did), files used of 16, data disk and mouse presence.
- `sys_tick`: stores the current second in `s[0]` and returns true only when it changed, which triggers a redraw once a second.

## How to run
Add to kmain after gfx_init: `gwin_open(GA_CALC);` then in your event loop call `gwin_click/gwin_move/gwin_release/gwin_key/gwin_tick` for key codes 5/6/8/7 and others, then `gwin_draw_all()` and `gfx_flip()`. Build with `bash build.sh` (it compiles all gfx*.cpp and gapp*.cpp) and run `qemu-system-x86_64 -drive format=raw,file=os.img,if=ide,index=0`.
