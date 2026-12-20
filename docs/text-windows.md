# Text apps as real windows (agent textwin)

## The idea in plain words

Notes, Files, Terminal, Snake and Settings are written as *blocking* functions: `run_notes(term)` has a
`while (true)` loop that calls `read_key()` and does not return until you press Esc. While such a function runs,
nothing else can run, so the desktop could only show one of them at a time.

We cannot rewrite them, so we give each app its own **stack** (its own private "call history") and let it
pause itself. This is called a *cooperative coroutine*:

* The desktop ("shell loop") says "app, run now" (`resume`).
* The app runs normally until it calls `read_key()` and there is no key waiting. Instead of waiting in a loop,
  `read_key()` says "I have nothing to do" and jumps back to the desktop (`co_yield`).
* Later, when a key/click arrives, the desktop puts it in the app's queue and calls `resume` again. The app
  continues exactly where it stopped, inside `read_key()`, and gets the key.

Nothing ever switches inside an interrupt handler, only at these well defined points, so it is safe.

## Files

| file | what it is |
|---|---|
| `gfx_task.cpp` | the coroutine runtime (stacks, switching, queues, the hooks the shell calls) |
| `gapp_textwin.cpp` | the 5 `GApp` window definitions (thin: they forward to gfx_task.cpp) |
| `gfx_text.cpp/.h` | now just `gfx_text_render()`: draws any 80x25 screen into the pixel back buffer |
| `gfx_task.h` | the shell hooks plus the small `co_*` API used by kernel.cpp |
| `patch.py` | edits `base3/kernel.cpp` (asserted replacements, writes CRLF); `kernel.cpp` is its output |

## The context switch (gfx_task.cpp, `co_switch`)

```
co_switch(&save, new_esp)
    movl 4(%esp), %eax     ; eax = address where to store OUR stack pointer
    movl 8(%esp), %edx     ; edx = the OTHER stack pointer
    pushl ebx, esi, edi, ebp ; the registers a C++ function must give back unchanged
    movl %esp, (%eax)      ; remember where we stopped
    movl %edx, %esp        ; from now on we are on the other stack
    popl ebp, edi, esi, ebx ; restore the other side's registers
    ret                    ; "return" - into wherever the other side stopped
```
A *new* app has never stopped, so `textwin_start` builds a fake stack that looks as if it had: four zero
registers and, as the return address, the function `co_entry`. The first `co_switch` therefore "returns" into
`co_entry`, which runs `kt_run_app(i)` (= `run_notes(term)` etc.). When that returns (user pressed Esc) the app is
marked `S_DONE` and switches back for good.

## What is swapped when an app runs (`resume`)

The old apps use kernel *global variables*. Before an app runs we save the desktop's values and install the app's:

* `text_buf` (the screen the `Terminal` writes to; also used by the timer's clock and by spawned tasks),
* `g_term`, `clock_row` (0), the caret variables, `gfx_text_x/y` (client position), `mouse_listening`,
* `gfx_text_active = true` (stops the old text pointer drawing; text_col() uses the event position),
* **`edit_buffer`**: Notes and the Terminal command `edit` both use it, so each app has its own copy. This is
  why editing in Notes and in the Terminal at once does not corrupt anything (tested).

After the app yields we store its values back and restore the desktop's. While the desktop runs, `text_buf`
points at the unused "sink" screen `gfx_text_shadow`, so the timer's clock writes land harmlessly.

Other globals (files table, settings, history, snake state) are either shared on purpose or only used by one app.

## The kernel.cpp changes (patch.py)

1. `read_key()` was renamed `read_key_raw()`. The new `read_key()` is: inside a coroutine -> `co_read_key()`,
   else `read_key_raw()`. So the old text-mode desktop (gfx_ok false) behaves exactly as before.
2. `poll_key()`, `wait_ticks()`, Snake's `hlt` and key flush, and `api_get_ticks()` (programs run from the
   Terminal, e.g. `countdown`, busy-wait on it) all check `co_current >= 0` and yield instead of spinning.
3. `text_col()/text_row()` use the client-relative position of the last mouse event inside a window.
4. Background tasks (`spawn spin|count|blink`) get a `screen` field: they draw on the screen of the window that
   started them, and `kt_cleanup` stops them when that window closes (otherwise they would write into freed memory).
5. `open_app()` no longer opens the old modal text window (`gfx_text_begin/end` are gone).
6. Small `extern "C"` glue (`kt_term_init`, `kt_run_app`, `kt_cleanup`) so gfx_task.cpp does not need the
   `Terminal` class.

The timer-driven preemptive scheduler (`schedule`) only saves/restores an `esp` value, so it does not care which
stack that points to; an interrupt that hits while an app runs simply uses the app's stack (64 KB, plenty).

## Window side (gapp_textwin.cpp / gfx_task.cpp)

* `init` -> `textwin_start`: allocate stack (64 KB) and screen (4000 bytes) with `kmalloc`, clear the screen,
  build the first stack frame, run to the first `read_key()`.
* `key/click/move/release` -> `textwin_send`: push an event (`code, x, y`) into a 32-entry ring queue and resume.
  Mouse events (5 press, 6 move, 20 release) are only queued when the app asked for the mouse
  (`mouse_listening` was true the last time it waited), exactly like before; moves are coalesced.
* `draw` -> `gfx_text_render`: runs of blank cells with the same background become one rectangle (fast),
  other cells use `gfx_char`. The caret (underline) is shown only in the front window and blinks every 50 ticks.
* `tick` (once a second): redraw the clock in the app's corner (`draw_clock()` into its own screen).
* `close` -> `textwin_stop`: push Esc and resume up to 20 times (so Notes saves), kill it if it still will not
  stop, stop its spawned tasks, free stack and screen.
* If the app finishes by itself (Esc, ...), the key/click handlers and `textwin_pump_all()` call `gwin_close`.
* `textwin_pump_all()` resumes apps whose timed wait (Snake, `tune`, `wait_ticks`) has passed.
* `textwin_take_dirty()` hashes every screen (FNV) and reports a change; `textwin_fast()` is true while an app is
  in a timed wait or the front window is a text window (needed so the caret blinks: the shell wakes every 5 ticks).

## How to build and run

```
cd swarm3/out/textwin/work     # a copy of base3 with these files
python3 ../patch.py ../../../base3/kernel.cpp kernel.cpp   # (already done in work/)
bash build.sh                  # builds os.img
qemu-system-x86_64 -m 64 -drive format=raw,file=os.img,if=ide,index=0 -drive format=raw,file=disk.img,if=ide,index=1 -vga std
```
Press Enter at the log-on, then use the Start menu.
