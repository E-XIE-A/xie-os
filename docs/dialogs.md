# gfx_dlg.cpp / gfx_dlg.h - the pixel dialogs, explained for a beginner

This file holds five public functions. Each one draws a screen with the `gfx_` drawing functions (they draw to a hidden back buffer; nothing shows until `gfx_flip()` copies it to the real screen).

## Things at the top
- `#include "gfx.h"` brings in the drawing functions. `extern volatile unsigned int ticks;` means "this variable lives in kernel.cpp, I just want to use it". `volatile` tells the compiler the value can change behind its back (an interrupt updates `ticks` 100 times a second).
- `char gdlg_user[16] = "Aaron";` is the user name typed at log on. 16 slots = 15 letters plus the 0 that ends every C string.

## Small helpers (all `static` = private to this file)
- `big_letter(pat, x, y, s, c)`: a letter is 7 rows of 5 characters like `"#...#"`. For every `#` it draws an `s` by `s` square with `gfx_fill`. So scale 8 makes each dot 8 pixels: big pixel-art letters without any font tricks.
- `big_xie(x, y, s, c)`: draws X, I, E side by side. Each letter is 5 dots wide, with 2 dots of gap, so the word is 19 dots wide.
- `slen`: counts characters until the 0 end marker.
- `text_center`: puts the text's middle at x by subtracting half its width.
- `dotted_rect`: draws the dotted "focus" rectangle by setting every second pixel along the four edges.
- `draw_button`: fills the face grey, then either draws a raised 3D edge (`GFX_BUTTON`) or, when `pressed`, a flat dark outline and moves the label 1 pixel down-right so it looks pushed in.
- `draw_window`: dark drop shadow, grey face, raised border, navy-to-light-blue title bar, bold white title.
- `inside`: true when a point is within a rectangle (used to see what the mouse clicked).

## gdlg_shutdown(initial)
1. Remember the old `mouse_listening` value and set it to true, otherwise `read_key()` never reports the mouse.
2. Copy the 352x192 pixels under the dialog into the static array `saved_px` with `gfx_getpixel` (the array is global because it is 270 KB, far too big for the stack).
3. Draw the dialog (`sd_draw`), `gfx_flip()` to show it.
4. Loop: `read_key()` waits for something. Code 6 = pointer moved (just move the arrow). Enter picks OK, Esc cancels, arrow keys flip between "Shut down" and "Restart". Code 5 = mouse press: we work out which of the drop-down box, OK or Cancel was hit, draw it pressed, and wait while `mouse_prev_left` (button still down) is true, re-drawing the pressed look only if the mouse leaves or re-enters the button. When released over the button, it takes effect.
5. On cancel, `gfx_pixel` writes the saved pixels back and `gfx_flip()` shows the original screen, exactly as it was.
6. Returns 0 = shut down, 1 = restart, -1 = cancel. `initial` is just which choice starts selected (0 or 1).

## gdlg_restart_screen / gdlg_shutdown_screen
`blue_screen` hides the pointer, paints a blue gradient, the small XIE word, the message, and an empty progress track. `blue_progress` fills 15 blocks, one every 8 hundredths of a second (about 1.2 s total). Restart then calls `reboot_now()`. Shut down paints black, prints the orange message, and plays the same beeps and waits as the old `shut_down()`, ending with `power_off()`.

## gdlg_boot_splash
Same steps as the old `run_boot_animation`: wordmark fades in (4 steps of 0.25 s), then 40 progress blocks, 4 hundredths each. At block 0 it calls `disk_init()`, at 14 `disk_load()` and `settings_load()`, at 30 it changes the status text. `splash_wait` is a copy of `boot_wait`: it returns true as soon as `key_head != key_tail` (a key is waiting); once true, waits are skipped but the init steps still run. At the end the three rising beeps play and the keyboard buffer is emptied (`key_tail = key_head`, with interrupts off by `cli`/`sti` while doing so).

## gdlg_logon
`lo_draw` repaints the whole dialog from the current text. Keys: printable characters are added to the field that has focus (max 15), Backspace removes the last one, Tab swaps field, Enter logs on. Password characters are drawn as `*`. Mouse: click a text box to focus it, press/release OK or "Shut Down..." (that calls `gdlg_shutdown(0)`; shut down or restart never return, cancel comes back to the log on). Note: key code 8 means both Backspace and "mouse released"; code 8 within 0.3 s of a mouse event is ignored.

## How to run it
There is nothing to run on its own. Put `gfx_dlg.cpp` and `gfx_dlg.h` beside kernel.cpp and run `bash build.sh` (it compiles every `gfx*.cpp`), then boot with the usual QEMU command. In kmain call `gdlg_boot_splash();` instead of `run_boot_animation(term);` and `gdlg_logon();` before the desktop. The old text `shut_down` and restart code can call `gdlg_shutdown(0)`, then `gdlg_shutdown_screen()` or `gdlg_restart_screen()`.
