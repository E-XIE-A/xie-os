// XIE settings kept on the data drive in /System/settings.txt (wallpaper, volume, mouse speed).
#ifndef GFX_CFG_H
#define GFX_CFG_H
struct XieCfg {
    int wp_preset;          // 0 aurora, 1..5 colour gradients, 6 = a picture (wp_path)
    char wp_path[128];      // "/Pictures/Sunset Hills.jpg"
    int volume;             // 0..15
    int mouse;              // 0 slow, 1 normal, 2 fast
    char assist_name[16];   // what the user calls the assistant (default "ARC")
};
extern XieCfg g_cfg;
void cfg_init();            // defaults, then reads the file and applies volume / mouse (call after fat_mount)
bool cfg_save();
void cfg_apply_wallpaper(); // sets the wallpaper from g_cfg (needs the picture decoder for pictures)
#endif
