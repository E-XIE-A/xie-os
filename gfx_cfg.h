// XIE settings kept on the data drive in /System/settings.txt (wallpaper, volume, mouse speed).
#ifndef GFX_CFG_H
#define GFX_CFG_H
struct XieCfg {
    int wp_preset;          // 0 aurora, 1..5 colour gradients, 6 = a picture (wp_path)
    char wp_path[128];      // "/Pictures/Sunset Hills.jpg"
    int volume;             // 0..15
    int mouse;              // 0 slow, 1 normal, 2 fast
    char assist_name[16];   // what the user calls the assistant (default "ARC")
    int tz_min;             // time zone: minutes east of UTC (Mountain = -420); the PC's clock is kept in UTC
    int dark;               // 1 = Dark Pro look, 0 = Aero look
    int tz_dst;             // 1 = switch to summer time by the US rules (2nd Sunday of March to 1st Sunday of November)
};
extern XieCfg g_cfg;
void cfg_init();            // defaults, then reads the file and applies volume / mouse (call after fat_mount)
bool cfg_save();
void cfg_apply_wallpaper(); // sets the wallpaper from g_cfg (needs the picture decoder for pictures)
#endif
