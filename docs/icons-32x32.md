# How the icons are made (beginner level)

An icon is just 32 rows x 32 columns = 1024 numbers. Each number is a colour index 0-15 from the
16-colour Windows palette (0 black, 7 silver, 15 white ...). The number 255 means "see-through".
`gfx_assets1.cpp` holds ten such lists, e.g. `const unsigned char icon32_notes[1024] = { ... };`
(`const unsigned char` = a read-only list of small numbers 0..255). The OS draws one with `gfx_sprite(x, y, icon32_notes, 32, 32)`.

You never type those 1024 numbers. `make_icons.py` (Python) draws each icon with small helpers and writes the .cpp file.

## The helpers in make_icons.py
- `Icon()` makes an empty 32x32 canvas, every pixel see-through (255).
- `px(x,y,c)` sets one pixel to colour c (x = column, y = row, 0,0 is top-left).
- `rect(x,y,w,h,c)` fills a rectangle; `box(...)` draws only its 1-pixel outline.
- `line(x0,y0,x1,y1,c)` draws a straight line; `disc(cx,cy,r,c)` a filled circle; `ring` a circle outline.
- `bevel(x,y,w,h)` a raised grey panel (white top-left edge, grey bottom-right edge) - the Windows 3D look.
- `outline()` adds a black border around everything that is drawn.
- Colour names (`K`=black, `WH`=white, `SI`=silver, `GY`=gray, `RE`=red, `BL`=blue ...) are the palette numbers.

## How to edit an icon
1. Open `make_icons.py`, find the function with the icon's name (`def clock():`).
2. Change a line, e.g. `a.rect(23,24,4,4,RE)` draws a red 4x4 square at column 23, row 24.
   Later lines draw over earlier ones.
3. Run: `python3 make_icons.py`. This rewrites `gfx_assets1.cpp` and `preview.png` (needs Python with Pillow for the preview).
4. Open `preview.png` to look at the result (each icon is shown 4x bigger, on the desktop blue and on grey).
5. Rebuild the OS as usual; the new icon is in.
