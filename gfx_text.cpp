// XIE text-mode emulation: paints an 80x25 text screen into the pixel back buffer.
#include "gfx.h"
#include "gfx_text.h"

// The "sink" screen. kernel.cpp points text_buf here while no text app is running
// (so the timer interrupt's clock writes land somewhere harmless).
volatile unsigned short gfx_text_shadow[80 * 25];
int gfx_text_x = 80;
int gfx_text_y = 94;

// Standard VGA 16-colour palette
static const unsigned int vga_rgb[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
};

// A cell is "blank" when drawing it only needs its background colour.
static bool blank_cell(unsigned short cell) {
    unsigned char ch = cell & 0xFF;
    return ch == 0 || ch == ' ';
}

void gfx_text_render(const unsigned short* cells, int cx, int cy, bool show_caret, int caret_row, int caret_col) {
    for (int r = 0; r < 25; r++) {
        int c = 0;
        while (c < 80) {
            unsigned short cell = cells[r * 80 + c];
            unsigned int bg = vga_rgb[(cell >> 12) & 15];
            if (blank_cell(cell)) {
                // merge a run of blank cells with the same background into one rectangle (much faster)
                int run = 1;
                while (c + run < 80) {
                    unsigned short n = cells[r * 80 + c + run];
                    if (!blank_cell(n) || ((n >> 12) & 15) != ((cell >> 12) & 15)) break;
                    run++;
                }
                gfx_fill(cx + c * 8, cy + r * 16, run * 8, 16, bg);
                c += run;
            } else {
                unsigned int fg = vga_rgb[(cell >> 8) & 15];
                gfx_char(cx + c * 8, cy + r * 16, (unsigned char)(cell & 0xFF), fg, (long)bg);
                c++;
            }
        }
    }
    if (show_caret && caret_row >= 0 && caret_row < 25 && caret_col >= 0 && caret_col < 80) {
        unsigned short cell = cells[caret_row * 80 + caret_col];
        unsigned int fg = vga_rgb[(cell >> 8) & 15];
        gfx_fill(cx + caret_col * 8, cy + caret_row * 16 + 14, 8, 2, fg);   // underline caret
    }
}

// Old modal text window is gone; the symbol stays so the text-mode fallback code in kernel.cpp still links.
void gfx_text_pump() {
}
