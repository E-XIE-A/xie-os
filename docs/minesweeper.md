# gapp_mines.cpp - Minesweeper (Beginner 9x9, 10 mines)

How the window manager uses it: `gapp_mines` is a `GApp`, a struct (a bundle of values) holding the window title, the icon, the client size (190x255) and 9 callback functions the window manager calls when something happens. At the very bottom of the file, `const GApp gapp_mines = { ... };` fills that bundle in. A `0` at the end means "no close callback".

## How to run it
There is nothing extra to run: the file is compiled by build.sh (it compiles every `gapp*.cpp`). Then boot XIE, open Minesweeper from the desktop. Mouse: click cells. Keys: `f` = flag mode on/off, `r` or `n` = new game. Click the smiley to restart. Turn on the Flag button (left of the smiley) and click a cell to place/remove a flag.

## Constants (`#define`)
`#define NAME value` makes the compiler replace NAME by value everywhere. `MN_W`/`MN_H` = 9 columns/rows, `MN_N` = 81 cells, `MN_MINES` = 10, `MN_CELL` = 18 pixels per cell. The `MN_..._X/Y/S` ones are positions and sizes of the panel, smiley, flag button, the two number displays and the field, all relative to the client's top-left corner. `MS_READY/PLAY/LOST/WON` are the 4 game states (numbers with names).

## The game data (static globals)
- `mn_mine[81]`: 1 where a mine is. `mn_cnt[81]`: how many mines touch each cell. `mn_st[81]`: 0 covered, 1 revealed, 2 flagged. Arrays start filled with zeros because they are global.
- `mn_state`, `mn_revealed` (revealed cells; 71 reveals = win), `mn_flags`, `mn_secs` (timer), `mn_hit` (mine you clicked, -1 none), `mn_flagmode`, `mn_press` (mouse button held on a cell, makes the "ooh" face), `mn_rng` (random number state).
- `static` = visible only inside this file. A cell number i maps to column `i % 9` (remainder) and row `i / 9` (integer division).

## Functions
- `mn_reset()`: loops over all 81 cells and zeroes the three arrays, then resets the counters and the state to READY. No mines exist until the first click.
- `mn_rand()`: xorshift random generator. `x ^= x << 13` mixes the bits by shifting and XOR-ing the number with itself; three such steps give a hard to predict sequence. Integer only.
- `mn_place(safe)`: called on the first reveal. Seeds the generator from `ticks` (100 Hz counter; multiplied by a big odd number to scatter it; if it ended up 0 we use 1 because xorshift would be stuck at 0). Then picks random cells with `% 81`, skipping the safe (clicked) cell and cells that already hold a mine, until 10 are placed. This is the "first click is never a mine" rule. The second loop counts, for every cell, the mines among its 8 neighbours (`dx`,`dy` from -1 to 1, skipping 0,0 and the edges).
- `mn_reveal(first)`: reveals a cell and flood-fills. There is no recursion; `stk[]` is a stack (a pile of cell numbers to process) and `sp` is how many are on it. If the revealed cell has 0 neighbouring mines it is pushed. We pop a cell, look at its 8 neighbours, reveal each covered one (flagged ones are left alone) and push those that are also 0. A cell is marked revealed when pushed, so it goes in at most once and 81 slots always suffice.
- `mn_win()`: state WON, auto-flags all mines, counter shows 0.
- `mn_cell_click(i)`: the game rule for a click on cell i. Ignored after win/loss. In flag mode it toggles a flag on covered cells. Otherwise: first click places mines and starts the timer (state PLAY); a mine means LOST and remembers `mn_hit`; else reveal and check for a win.
- `mn_edge`, `mn_raised`, `mn_sunken`: draw a 2 pixel 3D border using thin `gfx_fill` rectangles: top and left lines in one colour, bottom and right in another. Raised = white/gray, sunken = gray/white.
- `mn_seg[10]` and `mn_digit(x,y,code)`: 7-segment digits. Each digit is a number whose bits say which of the 7 bars are lit (bit 1 = top, 2 = upper right, 4 = lower right, 8 = bottom, 16 = lower left, 32 = upper left, 64 = middle). `if (m & 1)` tests one bit. Each lit bar is a red `gfx_fill` rectangle. Code 10 means only the middle bar (a minus sign, for a negative mine count).
- `mn_lcd(x,y,v)`: black box with a sunken edge and 3 digits. Splits v into hundreds/tens/ones with `/` and `%`; negative numbers show `-` plus two digits; values are clamped to 999 or -99.
- `mn_flag(x,y)`: draws the red flag: a loop makes the triangle (width 1,3,5,5,3,1 computed from distance to the middle row), then a black pole and base.
- `mn_mine_glyph(x,y)`: black ball by testing every pixel of the 18x18 box: with `dx,dy` measured from the middle (doubled to avoid fractions) a pixel is black when `dx*dx + dy*dy <= 81` (inside a circle). Then spikes and a white shine.
- `mn_numcol[9]`: the colour of numbers 1..8 (blue, green, red, navy, maroon, teal, black, gray).
- `mn_draw_cell(cx,cy,i)`: draws one cell. Covered/flagged = raised gray (+ flag). Revealed = flat gray with a thin top/left line, then either the number (drawn twice, 1 pixel apart, to look bold), or a mine (red background if it is the one you hit). On a loss, all mines are shown and wrong flags get a red X.
- `mn_face(x,y)`: raised button, then the yellow circle (distance test again: inside radius ~8.5 yellow, thin ring black), then eyes and mouth depending on state: dead X eyes when lost, sunglasses when won, round "ooh" mouth while pressing, smile otherwise.
- `mn_flagbtn(x,y)`: the Flag toggle: sunken (pressed) with the flag shifted 1 pixel when on, raised when off.
- `mn_init`, `mn_draw`: init resets the game; draw repaints everything from the state every time: background, panel, mine counter (`10 - flags`), timer, flag button, smiley, field, 81 cells. `(void)w;` tells the compiler we deliberately do not use that parameter.
- `mn_click(w,x,y)`: click coordinates are relative to the client. Checks in order: smiley (restart), Flag button (toggle), then the field: subtract the field origin, divide by 18 to get column/row. Returns true when the screen must be redrawn, false if the click hit nothing.
- `mn_move`: does nothing. `mn_release`: ends the "ooh" face. `mn_key`: `f` toggles flag mode, `r`/`n` restart. `mn_tick`: called once per second; adds 1 to the timer only while playing (it starts at the first reveal) up to 999.
