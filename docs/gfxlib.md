# gfx.cpp explained (for a beginner)

The library draws into a hidden "back buffer" (a big array of pixels in RAM at 0x2100000, 800*600 numbers, one 32-bit colour 0x00RRGGBB each). Nothing shows until you call gfx_flip(), which copies the back buffer to the real screen memory (the "linear framebuffer", LFB). This avoids flicker.

## Start-up: gfx_init()
1. It asks the Bochs/QEMU video card (ports 0x1CE/0x1CF, "BGA") for its ID register. An ID outside 0xB0C0..0xB0C5 means "no such card", so we return false and stay in text mode.
2. gfxi_find_lfb() scans the PCI bus (ports 0xCF8 = address, 0xCFC = data) for vendor 0x1234 / device 0x1111 and reads BAR0, which is where the screen memory lives (low 4 bits masked off because they are flag bits).
3. gfxi_read_font() runs BEFORE leaving text mode. VGA keeps its 8x16 font in "plane 2" of video memory; we switch the sequencer/graphics controller registers so plane 2 shows at 0xA0000, copy 256 glyphs (32 bytes apart, 16 used) into a table, then restore the old register values.
4. We disable the card, set 800, 600, 32 bits, then enable with flags 0x41 (enabled + use linear framebuffer).
5. We set mouse_max_x/y to 799/599 and clear the back buffer with `rep stosl`.

## Inline assembly
`rep stosl` repeats "store 32-bit value in EAX at [EDI], EDI += 4, ECX -= 1" ECX times: a very fast fill. `rep movsl` is the same for copying. The "+D", "+c", "a" parts tell the compiler which CPU registers hold the pointer, count, and value.

## memcpy / memset / memmove
The compiler sometimes calls these on its own. They use `rep movsb/stosb` directly in assembly, so they can never call themselves. memmove copies backwards (std) when the areas overlap.

## Clipping
gfx_clip sets four numbers (gcx0, gcy0, gcx1, gcy1). Every drawing function cuts its rectangle against them, so nothing is ever written outside the clip or outside the 800x600 screen.

## Drawing
- gfx_fill: clip, then fill each row with `rep stosl`. hline/vline/rect all use it.
- gfx_bevel: draws 3D edges from 1-pixel frames (gfxi_frame draws a frame with one colour for top+left and another for bottom+right). RAISED = white/dark-gray outside, light/gray inside. SUNKEN is the reverse. ETCHED = two nested frames of opposite colours. BUTTON = black outline + raised edge. FLAT = gray outline.
- gfx_mix: blends two colours per channel: (a*(256-t) + b*t) / 256, using integers only.
- Gradients: for each column (or row) compute t = i*256/(size-1), mix, fill a 1-pixel strip.
- gfx_char: for each of the 16 font rows, each bit (0x80 >> b) says if the pixel is set; set pixels get fg, unset ones get bg unless bg is negative (transparent).
- gfx_text_bold draws the text twice 1px apart. gfx_text_width = 8 * length.
- Sprites: one byte per pixel, index into gfx_pal16; 0xFF is skipped. The scaled version fills scale x scale squares.

## Screen and mouse arrow
gfx_flip_rect copies part of the back buffer to the screen, then redraws the arrow if it overlaps. The arrow (12x19, ASCII art: X black, . white) is drawn directly on the screen. gfx_cursor_set first restores the old arrow area from the back buffer, then draws the arrow at the new place. gfx_cursor_show(true/false) shows/hides it.

## How to run / test
Copy gfx.cpp next to kernel.cpp (build.sh compiles every gfx*.cpp), call `gfx_init()` first thing in kmain (before anything touches text mode is fine; it needs text mode still active to read the font), then `bash build.sh` and boot os.img in QEMU with `-vga std`.
