// XIE Help: built-in topics (everything works offline).
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"

#define HW 760
#define HH 500
#define SIDE 190
#define LINE_H 18
#define VISL ((HH - 24) / LINE_H)

struct Topic { const char* title; const char* text; };
static const Topic topics[] = {
{ "Getting started",
"Welcome to XIE!\n\n"
"XIE is a small operating system. It has a desktop, windows,\n"
"a Start menu, and apps for files, text, pictures, music and video.\n\n"
"The Start button (the green dinosaur, bottom left) opens the\n"
"menu with every app. Icons on the desktop open apps too:\n"
"double-click or select one and press Enter.\n\n"
"Drag a window by its title bar. The buttons at the top right\n"
"of a window minimize it or close it. Windows show up as\n"
"buttons on the taskbar; click one to bring it back.\n\n"
"Your files live on the data drive (a FAT32 drive). Without it\n"
"you can still use the apps, but nothing can be saved.\n"
"See \"The data drive\"." },
{ "Files",
"The Files app shows the folders and files of the data drive.\n\n"
"  Double-click / Enter    open a folder or a file\n"
"  Backspace / Up button   go up one folder\n"
"  N   new folder          R   rename\n"
"  C   copy                X   cut\n"
"  V   paste               Del delete (asks first)\n"
"  Up / Down arrows        choose a file\n\n"
"You can also drag a file onto a folder to move it. The Places\n"
"list on the left jumps straight to Music, Videos, Pictures or\n"
"Documents.\n\n"
"Files open in the right app: songs and videos in the Media\n"
"Player, pictures in Pictures, text files in Notepad." },
{ "Notepad",
"Notepad is a simple text editor.\n\n"
"  Type to write. Arrow keys, Home, End, PgUp and PgDn move.\n"
"  Backspace and Del erase.\n"
"  Click with the mouse to put the cursor somewhere.\n\n"
"Buttons at the top:\n"
"  New      start an empty file\n"
"  Open     type the name of a file to open, then press Enter\n"
"  Save     save (asks for a name the first time)\n"
"  Save As  save under a new name\n\n"
"A name without a folder is saved in the Documents folder.\n"
"A star after the name means there are unsaved changes.\n"
"Files up to 64 KB can be edited." },
{ "Media Player",
"Plays music (.wav) and videos (.xvd) from the Music and Videos\n"
"folders of the data drive.\n\n"
"  Space      play / pause        Enter   play the chosen song\n"
"  N / P      next / previous     S       stop\n"
"  H          shuffle             R       repeat\n"
"  /          search              Esc     leave a video\n"
"  Left/Right volume (or jump 10 s in a video)\n\n"
"MP3, MP4 and other formats must be converted first. On your\n"
"PC run  python tools\\pack_media.py  : it converts everything in\n"
"the media folder and builds a new data drive. A library.txt file\n"
"in the Music folder gives songs their titles, artists and stars." },
{ "Pictures",
"Shows .bmp (8, 24 and 32 bit) and .jpg pictures up to\n"
"2048 x 1536 pixels.\n\n"
"  Left / Right (or Prev / Next)  other pictures in the folder\n"
"  Wallpaper                      use the picture as your desktop\n"
"                                 background\n\n"
"Progressive JPEGs and PNG files are not supported yet.\n"
"Convert them to normal JPEG or BMP on your PC first." },
{ "Settings",
"Open Settings from the Start menu.\n\n"
"  Personalize      pick a wallpaper\n"
"  Date and Time    set the computer's clock\n"
"  Sound and Mouse  volume and pointer speed\n"
"  About XIE        information about this computer\n\n"
"Your choices are saved on the data drive in\n"
"System/settings.txt and come back after a restart." },
{ "The data drive",
"XIE keeps files on a FAT32 drive, the same format used by\n"
"USB sticks, so Windows and Linux can read it.\n\n"
"In QEMU the drive is the file xie-drive.vhd (third drive).\n"
"To put files on it from Windows: open Disk Management, choose\n"
"Action > Attach VHD, pick xie-drive.vhd, copy your files, then\n"
"eject the disk again before starting XIE.\n"
"Or put them in the media folder and run pack_media.py.\n\n"
"Always shut XIE down from the Start menu so everything is\n"
"written to the drive." },
{ "Keyboard shortcuts",
"Everywhere\n"
"  Esc            close a menu or dialog\n"
"  Arrow keys     move in lists\n"
"  Enter          open / confirm\n\n"
"Files: N R C X V Del Backspace\n"
"Media Player: Space N P S H R / Left Right\n"
"Pictures: Left Right\n"
"Notepad: type, arrows, Home End PgUp PgDn\n"
"Task Manager: Up Down, Del ends the task" },
{ "Troubleshooting",
"No sound?  XIE needs a Sound Blaster 16 sound card. In QEMU\n"
"add  -device sb16,audiodev=snd0  (run.ps1 does this).\n\n"
"Files shows \"No data drive found\"?  Start QEMU with\n"
"-drive format=raw,file=xie-drive.vhd,if=ide,index=2\n\n"
"A video is jerky?  Make it smaller with pack_media.py:\n"
"  python tools\\pack_media.py --fps 12 --vsize 400x226\n\n"
"The screen is black on a real PC?  XIE needs a BIOS (legacy)\n"
"boot. Turn on CSM / Legacy mode in the firmware setup." },
{ "About XIE",
"XIE is written in x86 assembly and C++ and runs on a PC\n"
"(or QEMU). It has its own boot loader, kernel, window system,\n"
"JPEG decoder, FAT32 driver and Sound Blaster 16 driver.\n\n"
"Parts of XIE were written with the help of Claude, an AI\n"
"assistant made by Anthropic.\n\n"
"Source code: github.com/E-XIE-A/xie-os" },
};
#define NT ((int)(sizeof(topics) / sizeof(topics[0])))
static int cur = 0, scroll = 0;

static int count_lines(const char* t) { int n = 1; while (*t) if (*t++ == '\n') n++; return n; }

static void hp_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, HW, HH, 0xFFFFFF);
    gfx_gradient_v(cx, cy, SIDE, HH, 0xE4ECF6, 0xCBD9EC);
    gfx_vline(cx + SIDE - 1, cy, HH, 0xA9BBD2);
    for (int i = 0; i < NT; i++) {
        int y = cy + 10 + i * 28;
        if (i == cur) { gfx_fill(cx + 6, y, SIDE - 14, 26, 0xFFFFFF); gfx_rect(cx + 6, y, SIDE - 14, 26, 0x7DA2CE); }
        gfx_text(cx + 14, y + 5, topics[i].title, i == cur ? 0x14202E : 0x2A3A4C, -1);
    }
    gfx_text_bold(cx + SIDE + 20, cy + 14, topics[cur].title, 0x1F3A5F, -1);
    gfx_hline(cx + SIDE + 14, cy + 38, HW - SIDE - 28, 0xBCC9DA);
    gfx_clip(cx + SIDE, cy + 44, HW - SIDE, HH - 52);
    const char* t = topics[cur].text;
    int line = 0, rows = VISL - 2;
    const char* s = t;
    while (*s) {
        const char* e = s; while (*e && *e != '\n') e++;
        if (line >= scroll && line < scroll + rows) {
            char b[96]; int n = 0;
            for (const char* p = s; p < e && n < 95; p++) b[n++] = *p;
            b[n] = 0;
            gfx_text(cx + SIDE + 20, cy + 48 + (line - scroll) * LINE_H, b, 0x1A2430, -1);
        }
        line++;
        s = *e ? e + 1 : e;
    }
    gfx_noclip();
    if (count_lines(t) > rows) gfx_text(cx + HW - 190, cy + HH - 20, "Up / Down: scroll", 0x7A8896, -1);
}
static bool hp_click(GWin* w, int x, int y) {
    (void)w;
    if (x < SIDE) { int i = (y - 10) / 28; if (y >= 10 && i >= 0 && i < NT) { cur = i; scroll = 0; } return true; }
    return false;
}
static bool hp_key(GWin* w, int key) {
    (void)w;
    int max = count_lines(topics[cur].text) - (VISL - 2); if (max < 0) max = 0;
    if (key == 1) { if (scroll > 0) scroll--; else if (cur > 0) { cur--; scroll = 0; } return true; }
    if (key == 2) { if (scroll < max) scroll++; else if (cur < NT - 1) { cur++; scroll = 0; } return true; }
    if (key == 17) { scroll = scroll > 10 ? scroll - 10 : 0; return true; }
    if (key == 18) { scroll = scroll + 10 < max ? scroll + 10 : max; return true; }
    return false;
}
static void hp_init(GWin* w) { (void)w; cur = 0; scroll = 0; }

const GApp gapp_help = { "Help", icon16_notes, HW, HH, hp_init, hp_draw, hp_click, 0, 0, hp_key, 0, 0 };
