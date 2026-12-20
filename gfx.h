// XIE pixel graphics: CONTRACT between all modules. Do not change signatures without telling the lead.
#ifndef GFX_H
#define GFX_H

#define GFX_W 1440   // screen width in pixels
#define GFX_HT 900   // screen height in pixels (1440x900; boot.asm and sbx.h know these numbers too)

// ---- state (defined in gfx.cpp) ----
extern bool gfx_ok;            // true once pixel mode is on (QEMU Bochs/VBE "BGA" 800x600x32). false = text mode fallback
extern int gfx_w, gfx_h;       // 800, 600
bool gfx_init();               // called first thing in kmain. Switches mode, sets mouse_max_x/y to gfx_w-1/gfx_h-1. Returns gfx_ok.

// ---- colours are 0x00RRGGBB ----
extern const unsigned int gfx_pal16[16];   // Windows classic 16 colours:
// 0 black 000000, 1 maroon 800000, 2 green 008000, 3 olive 808000, 4 navy 000080, 5 purple 800080, 6 teal 008080, 7 silver C0C0C0,
// 8 gray 808080, 9 red FF0000, 10 lime 00FF00, 11 yellow FFFF00, 12 blue 0000FF, 13 fuchsia FF00FF, 14 aqua 00FFFF, 15 white FFFFFF
#define GFX_TRANSP 0xFF        // sprite pixel value meaning "transparent"

// Windows 2000 classic theme colours
#define C_FACE      0xD4D0C8   // button/window face
#define C_HILITE    0xFFFFFF   // 3D highlight
#define C_LIGHT     0xE4E0D8   // (unused by some, optional)
#define C_SHADOW    0x808080   // 3D shadow
#define C_DKSHADOW  0x404040   // 3D dark shadow
#define C_DESKTOP   0x3A6EA5   // default desktop
#define C_TITLE_A   0x0A246A   // active title bar left (navy)
#define C_TITLE_B   0xA6CAF0   // active title bar right (light blue)
#define C_INACT_A   0x808080   // inactive title left
#define C_INACT_B   0xC0C0C0   // inactive title right
#define C_TEXT      0x000000
#define C_SELECT    0x0A246A   // selection highlight (navy)
#define C_WHITE     0xFFFFFF

#define GFX_RAISED  0          // gfx_bevel styles
#define GFX_SUNKEN  1
#define GFX_ETCHED  2
#define GFX_BUTTON  3          // raised, thicker (default push button, 2px outer + 2px inner)
#define GFX_FLAT    4          // 1px shadow outline

// ---- drawing: everything draws into an off-screen back buffer (gfx_w*gfx_h*4 bytes in RAM at 0x2100000). Nothing is visible until gfx_flip*. ----
void gfx_fill(int x, int y, int w, int h, unsigned int c);
void gfx_pixel(int x, int y, unsigned int c);
unsigned int gfx_getpixel(int x, int y);
void gfx_hline(int x, int y, int w, unsigned int c);
void gfx_vline(int x, int y, int h, unsigned int c);
void gfx_rect(int x, int y, int w, int h, unsigned int c);            // 1px outline
void gfx_bevel(int x, int y, int w, int h, int style);                // Win2000 3D edge drawn INSIDE the rect (does not fill)
void gfx_gradient_h(int x, int y, int w, int h, unsigned int c0, unsigned int c1);   // left c0 -> right c1
void gfx_gradient_v(int x, int y, int w, int h, unsigned int c0, unsigned int c1);   // top c0 -> bottom c1
unsigned int gfx_mix(unsigned int a, unsigned int b, int t256);       // t256 0..256, 0 = a, 256 = b
void gfx_char(int x, int y, unsigned char ch, unsigned int fg, long bg);   // 8x16 CP437 glyph; bg < 0 means transparent
void gfx_text(int x, int y, const char* s, unsigned int fg, long bg);
void gfx_text_bold(int x, int y, const char* s, unsigned int fg, long bg); // fake bold (draws twice, 1px apart)
int  gfx_text_width(const char* s);                                    // 8 px per character
void gfx_sprite(int x, int y, const unsigned char* px, int w, int h);  // palette16 indices, GFX_TRANSP skipped
void gfx_sprite_scaled(int x, int y, const unsigned char* px, int w, int h, int scale);
void gfx_clip(int x, int y, int w, int h);                             // restrict all drawing to this rect
void gfx_noclip();                                                     // back to the BASE clip (the whole screen unless a base clip is set)
// Base clip (additive): the desktop sets it to the rectangle it is repainting. gfx_clip() can only shrink it and gfx_noclip()
// returns to it, so nothing can draw outside the dirty rectangle. Always call gfx_reset_base_clip() when done.
void gfx_set_base_clip(int x, int y, int w, int h);
void gfx_reset_base_clip();
void gfx_get_base_clip(int* x, int* y, int* w, int* h);

// ---- screen ----
void gfx_flip();                                                       // copy whole back buffer to the screen (then redraws the mouse arrow)
void gfx_flip_rect(int x, int y, int w, int h);
void gfx_cursor_set(int x, int y);                                     // move the mouse arrow (cheap: restores old pixels from back buffer, draws arrow on screen only)
void gfx_cursor_show(bool on);
void gfx_text_font_ready();                                            // (internal) no-op for others

// ---- Vista additions (alpha blending, glossy icons, wallpaper) ----
// a = opacity 0..256 (256 = solid). All of these respect the clip like the other drawing calls.
void gfx_blend(int x, int y, int w, int h, unsigned int c, int a);                       // tint a rectangle (like frosted glass)
// gradient top c0 -> bottom c1, blended with opacity a0 (top) -> a1 (bottom); top_r / bot_r = corner rounding (0..5 px)
void gfx_blend_gv(int x, int y, int w, int h, unsigned int c0, unsigned int c1, int a0, int a1, int top_r, int bot_r);
// palette picture with alpha: pal = 256 entries of 0xAARRGGBB, px = w*h palette indexes
void gfx_icon(int x, int y, const unsigned int* pal, const unsigned char* px, int w, int h);
extern bool gfx_dark;                                      // Dark Pro look on/off (from Settings)
void gfx_set_remap(bool on);                              // turn the dark colour remap on while an app draws
void gfx_wallpaper_make();                                // renders the aurora wallpaper once (call at start-up)
void gfx_wallpaper_set_preset(int p);                     // 0 aurora, 1..5 colour gradients (Settings)
void gfx_wallpaper_from_pixels(const unsigned int* src, int w, int h, int stride);   // a picture as wallpaper
void gfx_wallpaper_blit(int x, int y, int w, int h);      // copies a part of it to the back buffer
void gfx_char_scaled(int x, int y, unsigned char ch, unsigned int fg, int s);   // glyph made of s*s pixel blocks
void gfx_blit_scaled(int dx, int dy, int dw, int dh, const unsigned int* src, int sw, int sh, int sstride);   // stretched picture (video frames)
void gfx_text_glow(int x, int y, const char* s, unsigned int fg);   // text with a soft dark outline (readable on glass)

#endif
