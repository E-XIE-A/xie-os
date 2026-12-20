// XIE pixel art assets: CONTRACT. All sprites are palette16 indices (see gfx.h gfx_pal16), 0xFF = transparent, row-major, W*H bytes.
#ifndef GFX_ASSETS_H
#define GFX_ASSETS_H
// 32x32 desktop icons (gfx_assets1.cpp)
extern const unsigned char icon32_notes[1024];
extern const unsigned char icon32_files[1024];
extern const unsigned char icon32_calc[1024];
extern const unsigned char icon32_terminal[1024];
extern const unsigned char icon32_snake[1024];
extern const unsigned char icon32_settings[1024];
extern const unsigned char icon32_computer[1024];   // "My Computer" (beige PC + monitor)
extern const unsigned char icon32_paint[1024];
extern const unsigned char icon32_mines[1024];
extern const unsigned char icon32_clock[1024];
// 16x16 small icons for Start menu, taskbar buttons, window title bars (gfx_assets2.cpp)
extern const unsigned char icon16_notes[256];
extern const unsigned char icon16_files[256];
extern const unsigned char icon16_calc[256];
extern const unsigned char icon16_terminal[256];
extern const unsigned char icon16_snake[256];
extern const unsigned char icon16_settings[256];
extern const unsigned char icon16_computer[256];
extern const unsigned char icon16_paint[256];
extern const unsigned char icon16_mines[256];
extern const unsigned char icon16_clock[256];
extern const unsigned char icon16_sysinfo[256];
extern const unsigned char icon16_restart[256];
extern const unsigned char icon16_shutdown[256];
// Start button dino head logo 20x16 (gfx_assets2.cpp). Green dino with back spikes, eye, teeth. Must read as a dino head at 20x16.
extern const unsigned char logo_dino[20 * 16];
#endif
