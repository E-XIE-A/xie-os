// ring 3 version of gfx.h: the same drawing calls the apps always used, but they only write draw commands (see uapp_rt.h).
#ifndef GFX_H
#define GFX_H
#include "uapp_rt.h"
#define GFX_W 1440
#define GFX_HT 900
#define GFX_TRANSP 0xFF
#define C_FACE      0xD4D0C8
#define C_HILITE    0xFFFFFF
#define C_LIGHT     0xE4E0D8
#define C_SHADOW    0x808080
#define C_DKSHADOW  0x404040
#define C_DESKTOP   0x3A6EA5
#define C_TITLE_A   0x0A246A
#define C_TITLE_B   0xA6CAF0
#define C_INACT_A   0x808080
#define C_INACT_B   0xC0C0C0
#define C_TEXT      0x000000
#define C_SELECT    0x0A246A
#define C_WHITE     0xFFFFFF
#define GFX_RAISED  0
#define GFX_SUNKEN  1
#define GFX_ETCHED  2
#define GFX_BUTTON  3
#define GFX_FLAT    4
extern const unsigned int gfx_pal16[16];
#endif
