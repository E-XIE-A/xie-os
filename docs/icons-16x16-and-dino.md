# gfx_assets2.cpp explained (beginner level)

## What is in the file
Fourteen arrays of numbers, each one a tiny picture:
- `icon16_notes` ... `icon16_shutdown`: 13 icons, 16 pixels wide and 16 tall = 256 numbers each.
- `logo_dino`: the Start-button dino head, 20 wide and 16 tall = 320 numbers.

## How to read one line
    const unsigned char icon16_notes[256] = { 0xFF,0xFF,... };
- `const` = the numbers never change, so the compiler can put them in read-only memory.
- `unsigned char` = one byte (a number 0 to 255), exactly enough for one pixel.
- `icon16_notes` = the name; `[256]` = how many numbers it holds (16 x 16).
- `{ ... }` = the list of numbers. Each source line is one row of 16 pixels, left to right, rows top to bottom.
- `0x..` is hexadecimal (base 16): 0x0A is 10, 0xFF is 255.

## What each number means
- 0 to 15 = a colour from the 16-colour table `gfx_pal16` in gfx.h (0 black, 2 green, 7 silver, 8 gray, 9 red, 10 lime, 12 blue, 15 white ...).
- 0xFF (255) = "transparent": `gfx_sprite` skips that pixel so the background shows through.
- The first line `#include "gfx_assets.h"` makes the compiler check that our arrays match the declarations the other files use.

## How the file is made (make_icons2.py)
The .cpp is generated; do not edit it by hand, edit the Python script and run `python3 make_icons2.py`.
- Some icons are drawn as text pictures: one letter = one pixel (`K` black, `W` white, `Y` yellow, `.` transparent ...). The `LEG` table turns letters into numbers.
- Round shapes (gear, clock, snake, arrows) are made with small helpers: `disc` fills a circle, `rect` fills a rectangle, and `outline` adds a 1-pixel dark border around everything drawn.
- The dino is a 20x16 text picture (`o` dark green, `L` lime, `k` black eye, `w` white, `m` maroon mouth inside).
- The script also writes preview.png so you can see the result.

## How to use them (in C++)
    gfx_sprite(x, y, icon16_files, 16, 16);
    gfx_sprite(x, y, logo_dino, 20, 16);
## How to build / test
    python3 make_icons2.py
    g++ -m32 -ffreestanding -fno-exceptions -fno-rtti -nostdlib -O0 -c gfx_assets2.cpp -I ../../base2
(build.sh compiles every gfx*.cpp automatically, so just drop the file in the project folder.)
