// XIE browser sandbox: the memory map and the "mailbox" shared by the kernel (ring 0) and the page renderer (ring 3).
//
// WHY: a web page is written by a stranger. Reading it (HTML, CSS, PNG, JPEG) is the most dangerous thing XIE does. So that
// reading happens in a "renderer" that runs in ring 3, inside a fixed 24 MB box of memory. The CPU forbids it to touch anything
// outside the box. The kernel only ever does three things with the box: it writes a request into the mailbox, lets the renderer
// run (with a time limit), and reads back small answers (numbers, a short text, and a bitmap that it copies to the screen).
// If the renderer is attacked and breaks, the attacker still sits in the box. Nothing else (files, keys, other programs) is reachable.
#ifndef SBX_H
#define SBX_H

#include "gfx_html.h"

// ---- the box: 24 MB = six 4 MB pages, the only user-accessible memory while the renderer runs (needs 128 MB of RAM) ----
#define SB_BASE      0x4000000u        // 64 MB
#define SB_END       0x5800000u        // 88 MB
#define SB_PD_FIRST  16                // page directory entries 16..21 (4 MB each)
#define SB_PD_LAST   21
#define SB_BSS       0x4080000u        // code + data live in 0x4000000..0x407FFFF, zero-filled variables in 0x4080000..0x40FFFFF
#define SB_BSS_END   0x4100000u
#define SB_MAIL      0x4100000u        // the mailbox (64 KB)
#define SB_STACK_LO  0x4110000u
#define SB_STACK_TOP 0x4150000u        // the renderer's stack (256 KB)
#define SB_OUT       0x4200000u        // pixels the renderer draws (kernel copies them to the screen)
#define SB_OUT_MAX   0x500000u         // 5 MB = up to 1440 x 900 pixels
#define SB_MAX_W     1440
#define SB_MAX_H     900
#define SB_IN        0x4700000u        // the page bytes (written by the kernel)
#define SB_IN_MAX    0x240000u
#define SB_HEAP      0x4A00000u        // the renderer's memory for pages, pictures ...
#define SB_HEAP_END  0x5800000u

// ---- commands (mailbox.cmd) ----
enum {
    SBX_INIT = 1,        // set up memory
    SBX_LOAD = 2,        // a0 = length of the page bytes at SB_IN; url + mime in the mailbox. ret = 1 ok / 0 failed. info is filled in
    SBX_FREE = 3,        // forget the page
    SBX_DRAW = 4,        // a0 = width, a1 = height, a2 = scroll. Pixels (a0 x a1) appear at SB_OUT
    SBX_LINK_AT = 5,     // a0 = x, a1 = y (page coordinates). ret = link number or -1
    SBX_LINK_URL = 6,    // a0 = link number. The text appears in mailbox.outstr
    SBX_FIND_SET = 7,    // mailbox.text = what to look for. ret = number of matches
    SBX_FIND_GO = 8      // a0 = match number. ret = the page y position or -1
};

#define SBX_URL_MAX 2304

// A request from the renderer to download a picture or style sheet. The KERNEL decides whether that is allowed (same site only,
// a limited number of files, a size limit) and does the download. The renderer never touches the network.
struct SbxFetch {
    char url[SBX_URL_MAX];
    unsigned int dest;          // where to put the bytes (must be inside the renderer's heap)
    unsigned int cap;           // how many bytes fit there
    unsigned int maxlen;        // biggest file the renderer wants
    int rc;                     // answer: 0 = ok, otherwise a WEB_E_ code
    unsigned int len;           // answer: size of the file
    char mime[48];              // answer: its type
};

struct SbxMail {
    unsigned int magic;
    unsigned int cmd;
    int ret;
    unsigned int ticks;         // the kernel's clock, copied in before every call
    unsigned int guard;         // the stack canary value (the renderer's __stack_chk_guard IS this field: see build.sh --defsym)
    int a0, a1, a2, a3;
    char url[SBX_URL_MAX];
    char mime[48];
    char text[256];
    char outstr[SBX_URL_MAX];
    char visit_url[SBX_URL_MAX];
    HtmlInfo info;
    unsigned char font[4096];   // the 8x16 screen font (the renderer has no access to the kernel's copy)
    SbxFetch fetch;
};
#define SBX_MAGIC 0x53425831u    // "SBX1"
#define SBX_GUARD_OFFSET 16      // offsetof(SbxMail, guard); checked in gfx_sandbox.cpp and used by build.sh

#endif
