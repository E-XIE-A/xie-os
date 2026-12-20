// XIE ring 3 app box: the memory map and the "mailbox" shared by the kernel (ring 0) and a GUI app that runs in ring 3.
//
// WHY: the apps (Notepad, Paint, ...) used to run inside the kernel, so one bug in one of them (for example in how it reads a
// file somebody sent you) could take over the whole computer. Here an app runs in ring 3 inside a fixed 4 MB box. The CPU forbids
// it to touch anything outside the box, and it has no access to the screen, the disk, the network, the keys or other apps. All it can do
//   * read a request (a key, a click ...) from the mailbox,
//   * write "draw commands" (fill, text ...) into the mailbox: the KERNEL checks them and draws them into the app's window,
//   * ask the kernel, through a very small list of system calls, to read or write one file (the kernel checks the name and the size).
// If the app breaks a rule or loops for too long, only the app is stopped; its window shows a message and can be restarted.
#ifndef UA_H
#define UA_H

#define UA_BASE      0x6000000u        // 96 MB
#define UA_END       0x6400000u        // 100 MB (4 MB)
#define UA_BSS       0x6040000u        // code + read-only data + data live in UA_BASE..UA_BSS, zero-filled variables above
#define UA_BSS_END   0x6100000u
#define UA_MAIL      0x6100000u        // the mailbox (about 260 KB: 60000 draw numbers + the text pool)
#define UA_STACK_LO  0x6150000u
#define UA_STACK_TOP 0x6190000u        // 256 KB stack
#define UA_DATA      0x6200000u        // 2 MB for big buffers (the second 2 MB page of the box)
#define UA_NEEDS_RAM 0x6400000u        // the machine must have at least this much memory (for the first box)
#define UA_SLOTS     6                 // several apps can run at the same time: each has its own box (4 MB of real memory) that the CPU shows at 0x6000000
#define UA_SLOT_PHYS(k) (UA_BASE + (unsigned int)(k) * 0x400000u)   // where box k really is in memory (box 0 = 96 MB, box 1 = 100 MB ...) (for the first box)
#define UA_SLOTS     6                 // several apps can run at the same time: each has its own box (4 MB of real memory) that the CPU shows at 0x6000000
#define UA_SLOT_PHYS(k) (UA_BASE + (unsigned int)(k) * 0x400000u)   // where box k really is in memory (box 0 = 96 MB, box 1 = 100 MB ...)

// ---- commands from the kernel (mailbox.cmd). ret = 1 means "redraw the window" ----
enum {
    UA_INIT = 1,      // start up
    UA_DRAW = 2,      // write the draw commands for the whole client area (coordinates relative to its top-left corner)
    UA_CLICK = 3,     // a0 = x, a1 = y
    UA_MOVE = 4,      // a0 = x, a1 = y, a2 = left button down
    UA_RELEASE = 5,   // a0 = x, a1 = y
    UA_KEY = 6,       // a0 = key code (as read_key() returns it)
    UA_TICK = 7,      // once a second
    UA_OPEN = 8,      // open the file named in mailbox.path
    UA_CLOSE = 9,
    UA_RESIZE = 11,   // the window was maximised or resized: a0 = new client width, a1 = new client height (draw again afterwards)
    UA_FETCH = 10     // the secure-connection box only: fetch one https page (request and result: struct UaFetch at UA_REQ)
};

// ---- draw commands (mailbox.cmds[]): an op number followed by its arguments, all ints ----
enum {
    UAC_FILL = 1,        // x y w h color
    UAC_RECT = 2,        // x y w h color        (1 pixel outline)
    UAC_HLINE = 3,       // x y w color
    UAC_GRAD_V = 4,      // x y w h color_top color_bottom
    UAC_TEXT = 5,        // x y color bg pool_offset      (bg < 0: transparent; the text is a zero ended string in mailbox.pool)
    UAC_CHAR = 6,        // x y ch color bg
    UAC_CLIP = 7,        // x y w h               (inside the window only)
    UAC_NOCLIP = 8,
    UAC_PIXEL = 9,       // x y color
    UAC_VLINE = 10,      // x y h color
    UAC_BEVEL = 11,      // x y w h style
    UAC_TEXT_BOLD = 12,  // like TEXT
    UAC_BLEND = 13,      // x y w h color alpha
    UAC_BLEND_GV = 14,   // x y w h c0 c1 a0 a1 top_r bot_r
    UAC_GRAD_H = 15,     // x y w h color_left color_right
    UAC_SPRITE = 16,     // x y ptr w h scale        (ptr: palette16 picture inside the app's own box)
    UAC_ICON = 17,       // x y palptr pxptr w h     (256 colours 0xAARRGGBB + one byte per pixel, both inside the box)
    UAC_BLIT = 18,       // x y w h ptr sw sh stride (a picture of 0x00RRGGBB pixels inside the box, stretched to w*h)
    UAC_CHAR_SCALED = 19 // x y ch color scale
};

// ---- system calls an app may make (int 0x80, eax = number; the arguments are in the mailbox) ----
enum {
    UAS_EXIT = 0,
    UAS_TEXT_WIDTH = 20,   // mailbox.text -> width in pixels
    UAS_FILE_STAT = 21,    // mailbox.path -> size, or -1 = not found, -2 = it is a folder
    UAS_FILE_READ = 22,    // mailbox.path, a0 = destination (inside the box), a1 = room -> bytes read or -1
    UAS_FILE_WRITE = 23,   // mailbox.path, a0 = source (inside the box), a1 = length -> 0 ok or -1  (missing folders are made)
    UAS_DRIVE_OK = 24,     // 1 if there is a data drive
    UAS_FILE_READ_AT = 26, // like FILE_READ but starting at byte a2 of the file
    UAS_FILE_LIST = 27,    // mailbox.path = folder, a0 = destination (UaDirEnt[]), a1 = how many (max 64), a2 = skip -> how many were written, or -1
    UAS_FILE_MKDIR = 28,   // mailbox.path = the new folder (parents are made too) -> 0 / -1
    UAS_FILE_DELETE = 29,  // mailbox.path -> 0 / -1   (a folder is deleted with everything inside; never "/" and never /System)
    UAS_FILE_RENAME = 30,  // mailbox.path, mailbox.text = the new name (no "/") -> 0 / -1
    UAS_FILE_MOVE = 31,    // mailbox.path, mailbox.text = the folder to move it into -> 0 / -1
    UAS_FILE_COPY = 32,    // mailbox.path, mailbox.text = the full path of the copy -> 0 / -1
    UAS_DRIVE_INFO = 33,   // a0 = 0: free KB, 1: total KB, 2: label (written to mailbox.text, returns its length)
    UAS_MEDIA_INFO = 39,   // a0 = UAM_xxx (list of the media disk: count, one entry, file name, playlists), a1 = index, a2 = destination (inside the box)
    UAS_MEDIA_READ = 40,   // a0 = destination (inside the box), a1 = bytes (max 1 MB), a2 = offset, a3 = track -> 1 ok / 0 failed (the app decodes pictures and video itself)
    UAS_AUDIO = 41,        // a0 = UAA_xxx (play, pause, seek, volume ...), a1 = argument -> result. The sound card driver stays in the kernel; it stops when the app that started the sound is stopped.
    UAS_NET_SEND = 44,     // the secure-connection box only: a0 = data (inside the box), a1 = length (1..16400) -> bytes taken (0 = try again), -1 = connection closed. Only on the ONE connection the kernel opened for it.
    UAS_NET_RECV = 45,     // a0 = buffer (inside the box), a1 = size (1..16400) -> bytes (0 = nothing yet), -1 = closed
    UAS_CLIP_SET = 47,     // a0 = text (inside the box), a1 = length (0..4096): put it on the shared clipboard -> 0
    UAS_CLIP_GET = 48,     // a0 = buffer (inside the box), a1 = room (0..4096): copy the clipboard text there -> bytes copied
    UAS_RANDOM = 46,       // a0 = buffer (inside the box), a1 = bytes (1..256): random bytes from the kernel's generator
    UAS_SYS = 43,          // a0 = UASY_xxx (what the Settings / Task Manager / System Properties apps need to read or set), a1..a3 = arguments -> result (see below)
    UAS_WRITE_PATCH = 42,  // after UAS_WRITE_END: a0 = 512 bytes (inside the box) that replace the first 512 bytes of that file (headers known only at the end) -> 0 / -1
    UAS_WRITE_BEGIN = 36,  // mailbox.path = a file to write piece by piece (made new / replaced) -> 0 / -1. One at a time per app.
    UAS_WRITE_DATA = 37,   // a0 = source (inside the box), a1 = length (max 8 MB) -> 0 / -1
    UAS_WRITE_END = 38,    // finish the file -> 0 / -1 (an unfinished file is closed when the app is stopped or restarted)
    UAS_OPEN_APP = 35,     // a0 = GA_MEDIA / GA_PICTURES / GA_NOTEPAD / GA_CODE, mailbox.path = the file (for the Media Player: just its name) -> 0 / -1. The window opens after the app's event ends.
    UAS_WALLPAPER = 34,    // a0 = pixels (0x00RRGGBB, inside the box), a1 = w, a2 = h, a3 = stride, mailbox.path = the picture file -> 0 / -1: it becomes the desktop wallpaper
    UAS_DATETIME = 25      // a0 = 0: date as year*512 + month*32 + day;  a0 = 1: time as hour*4096 + minute*64 + second
};

enum { UAM_INIT = 0, UAM_COUNT = 1, UAM_ENTRY = 2, UAM_FILE = 3, UAM_PL_COUNT = 4, UAM_PL_NAME = 5 };
enum { UAA_PLAY = 0, UAA_SEEK = 1, UAA_MILLIS = 2, UAA_LEVELS = 3, UAA_PAUSE = 4, UAA_STOP = 5, UAA_PLAYING = 6, UAA_PAUSED = 7, UAA_TRACK = 8,
       UAA_SECONDS = 9, UAA_TOTAL = 10, UAA_SETVOL = 11, UAA_VOL = 12, UAA_CARD = 13,
       UAA_FEED_RESET = 14,  // a1 = first byte offset: forget the sound the app handed over (generated sound, e.g. the Video Editor preview)
       UAA_FEED_PUSH = 15,   // a1 = source (inside the box), a2 = bytes: more sound, directly after what was handed over before -> bytes taken or -1
       UAA_FEED_BEGIN = 16,  // a1 = rate, a2 = channels, a3 = total bytes: start playing the handed-over sound
       UAA_FEED_END = 17,    // -> offset where the handed-over sound ends
       UAA_FEED_REQ = 18 };  // -> offset up to which the sound card has asked for sound so far

struct UaDirEnt {                // one line of a folder listing (UAS_FILE_LIST)
    char name[64];
    int attr;                    // 0x10 = folder
    unsigned int size;
    unsigned int date, time;     // FAT date / time
};
#define UA_NCMD  60000
#define UA_POOL  16384
struct UaMail {
    unsigned int magic;
    unsigned int cmd;
    int ret;
    unsigned int ticks;
    unsigned int guard;           // the stack canary value (the app's __stack_chk_guard IS this field: see build.sh --defsym)
    unsigned int heap_lo, heap_hi;   // the memory the app may use for its own big buffers (set by the kernel when the app starts)
    int a0, a1, a2, a3;
    int fast;                     // the app sets this to 1 while it wants to be redrawn about 20 times a second (playing a movie, exporting), 0 otherwise
    unsigned int ncmd;            // how many ints of cmds[] the app used (DRAW)
    char path[256];
    char text[256];
    int cmds[UA_NCMD];
    char pool[UA_POOL];
};
#define UA_MAGIC 0x31415541u      // "AU A1"
#define UA_GUARD_OFFSET 16

#endif

// ---- UAS_SYS: the few machine settings the small system apps may read or change. The kernel checks every value and every buffer. ----
enum { UASY_GET = 0,        // a1 = destination (a UaSys inside the box): a snapshot of the machine state
       UASY_WIN_COUNT = 1,  // -> number of open windows
       UASY_WIN_AT = 2,     // a1 = index, a2 = destination (a UaSysWin inside the box) -> 0 / -1
       UASY_WIN_OPEN = 3,   // a1 = GA_xxx: open (or focus) that app's window. Done by the kernel soon after the call (never inside the app's own event)
       UASY_WIN_CLOSE = 4,  // a1 = GA_xxx: close that app's window (also done later by the kernel)
       UASY_SET_VOL = 5,    // a1 = 0..15
       UASY_SET_MOUSE = 6,  // a1 = 0 slow, 1 normal, 2 fast
       UASY_SET_WALL = 7,   // a1 = 0..5 (one of the built-in wallpapers)
       UASY_SET_TIME = 8,   // a1 = 5 ints inside the box: year 2000..2099, month, day, hour, minute -> 0 / -1
       UASY_BEEP = 9,
       UASY_WIN_MIN = 10,   // a1 = GA_xxx: bring that app's window forward, or minimise it if it is already in front (done later by the kernel)
       UASY_SET_TZ = 12,    // a1 = minutes east of UTC (-720..840), a2 = 1 for US summer time -> 0 / -1
       UASY_SET_LOOK = 13,  // a1 = 1 Dark Pro, 0 Aero
       UASY_SET_ANAME = 11 }; // mailbox.text = the name the user gives the assistant (1..15 printable characters) -> 0 / -1     // a1 = Hz (100..4000), a2 = hundredths of a second (1..50)
struct UaSys {
    unsigned int ticks, heap_used, heap_total, fat_free_kb, fat_total_kb;
    int files_used, disk_present, mouse_present, sound_card, volume, mouse, wp_preset, fat_ok;
    char label[16], os_name[16], wp_path[128];
    char aname[16];                                                           // what the user calls the assistant
    int sec_login_gate, sec_sandbox, sec_sandboxed, sec_encryption, sec_network, sec_firewall; char sec_note[48];   // what "security status" reports
    int dark;                                                                 // 1 = Dark Pro look
    int tz_min, tz_dst;                                                       // time zone (minutes east of UTC) and summer time on/off
};
struct UaSysWin { int app, front; char title[32]; unsigned int pal[256]; unsigned char px[256]; };   // px / pal: the 16 x 16 window icon

// ---- the secure-connection (HTTPS / TLS 1.3) box: the kernel opens the TCP connection and hands over only that one connection; the box does the
// whole handshake, checks the certificate, encrypts / decrypts and returns the plain page. The kernel treats everything that comes back as hostile. ----
#define UA_REQ 0x61A0000u
struct UaFetch {
    char host[104]; char path[312];         // request (written by the kernel)
    unsigned int date, time;                // now as YYYYMMDD and hhmmss (UTC as the clock shows it)
    unsigned int max;                       // largest page the kernel will take
    int rc, tls_err, tls_cert, clean;       // result (written by the box): rc = bytes of page, or -3 / -5 like net_fetch_https_port; clean = ended with close_notify
    unsigned int len, data;                 // the page: len bytes at address data (inside the box)
    char errtext[420];                      // a sentence for the error page
};
