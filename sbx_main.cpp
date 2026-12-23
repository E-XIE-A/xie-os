// XIE page renderer. THIS PROGRAM RUNS IN RING 3, inside the 24 MB box described in sbx.h.
//
// It contains the parts of the browser that read untrusted data: the HTML/CSS engine (html_engine.cpp) and the PNG and JPEG
// decoders. It has no access to the network, the disk or the screen: the CPU stops it if it tries to touch memory outside the box.
// It talks to the kernel in exactly two ways:
//   * the MAILBOX (sbx.h): the kernel writes a command, this program does it and writes the answer back, then calls exit;
//   * two system calls while it works: 10 = "please download this picture/style sheet" (the kernel checks and decides),
//                                      11 = "has the user visited this address?" (to colour links).
// Because it only has its own small box, a bug in the page reading code can no longer take over the computer.
#include "sbx.h"
#include "gfx.h"
#include "gfx_html.h"
#include "gfx_web.h"

#define SBM ((SbxMail*)SB_MAIL)

// =============================================================================================================
// the few C library functions the engine needs (the kernel's own copies are not reachable from here)
// =============================================================================================================
extern "C" {
void* memcpy(void* d, const void* s, unsigned n) { void* r = d; asm volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory"); return r; }
void* memset(void* d, int c, unsigned n) { void* r = d; asm volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory"); return r; }
void* memmove(void* d, const void* s, unsigned n) {
    unsigned char* a = (unsigned char*)d; const unsigned char* b = (const unsigned char*)s;
    if (a < b) { while (n--) *a++ = *b++; } else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
int memcmp(const void* x, const void* y, unsigned n) {
    const unsigned char* a = (const unsigned char*)x; const unsigned char* b = (const unsigned char*)y;
    for (unsigned i = 0; i < n; i++) if (a[i] != b[i]) return a[i] - b[i];
    return 0;
}
// the stack canary (the kernel puts a random number into mailbox.guard before every call: see --defsym in build.sh)
// If the canary is damaged, an overflow happened: stop at once (exit code 99) instead of letting it steer the CPU.
void __stack_chk_fail() { asm volatile ("int $0x80" : : "a"(0), "b"(99)); for (;;) {} }
}

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }

// =============================================================================================================
// memory: a simple allocator over the heap part of the box. Blocks sit one after another; free() marks a block free and
// malloc() joins neighbours that are both free when it runs short.
// =============================================================================================================
struct Blk { unsigned size; unsigned used; };            // size includes this 8 byte header
static void heap_init() { Blk* b = (Blk*)SB_HEAP; b->size = SB_HEAP_END - SB_HEAP; b->used = 0; }
static void heap_join() {
    Blk* b = (Blk*)SB_HEAP;
    while ((__UINTPTR_TYPE__)b < SB_HEAP_END && b->size) {
        Blk* n = (Blk*)((char*)b + b->size);
        if (!b->used && (__UINTPTR_TYPE__)n < SB_HEAP_END && !n->used && n->size) b->size += n->size;
        else b = n;
    }
}
void* kmalloc(unsigned int n) {
    n = (n + 7) & ~7u;
    unsigned need = n + 8;
    if (need < n || need > SB_HEAP_END - SB_HEAP) return 0;
    for (int pass = 0; pass < 2; pass++) {
        for (Blk* b = (Blk*)SB_HEAP; (__UINTPTR_TYPE__)b < SB_HEAP_END && b->size; b = (Blk*)((char*)b + b->size)) {
            if (b->used || b->size < need) continue;
            if (b->size >= need + 16) { Blk* r = (Blk*)((char*)b + need); r->size = b->size - need; r->used = 0; b->size = need; }
            b->used = 1;
            return b + 1;
        }
        heap_join();
    }
    return 0;
}
void kfree(void* p) {
    if (!p) return;
    Blk* b = (Blk*)p - 1;
    if ((__UINTPTR_TYPE__)b < SB_HEAP || (__UINTPTR_TYPE__)b >= SB_HEAP_END) return;
    b->used = 0;
}

// =============================================================================================================
// drawing: the same functions the engine always used (gfx_fill, gfx_char ...), but they paint into the box's own bitmap
// =============================================================================================================
extern const unsigned char gfx_font_aa_reg[95 * 64];
static unsigned int* B = (unsigned int*)SB_OUT;
static int BW = 1, BH = 1;                                // bitmap size = stride
static int cx0, cy0, cx1, cy1;                            // clip rectangle
// Dark Pro for web pages: while D is true every colour the page draws is turned into its dark twin (pictures are left alone).
// Light greys become near-black, dark text becomes silver, strong colours stay (very dark ones are lightened so they can be read).
static bool D = false;
static unsigned int dk(unsigned int c) {
    if (!D) return c;
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int lum = (r * 77 + g * 150 + b * 29) >> 8;
    if (mx - mn > 64) {
        if (lum >= 100) return c;
        return (((unsigned)(r + (255 - r) * 140 / 256)) << 16) | (((unsigned)(g + (255 - g) * 140 / 256)) << 8) | (unsigned)(b + (255 - b) * 140 / 256);
    }
    int t = 255 - lum;
    int n = 14 + ((t * t * 55 / 255 + t * 45) / 100) * 198 / 255;
    return ((unsigned)n << 16) | ((unsigned)(n + 2) << 8) | (unsigned)(n + 5);
}

void gfx_clip(int x, int y, int w, int h) {
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > BW) x1 = BW;
    if (y1 > BH) y1 = BH;
    if (x1 < x) x1 = x;
    if (y1 < y) y1 = y;
    cx0 = x; cy0 = y; cx1 = x1; cy1 = y1;
}
void gfx_noclip() { cx0 = 0; cy0 = 0; cx1 = BW; cy1 = BH; }
void gfx_fill(int x, int y, int w, int h, unsigned int c) {
    c = dk(c);
    int x1 = x + w, y1 = y + h;
    if (x < cx0) x = cx0;
    if (y < cy0) y = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x >= x1 || y >= y1) return;
    for (int j = y; j < y1; j++) { unsigned int* d = B + j * BW + x; for (int i = x; i < x1; i++) *d++ = c; }
}
void gfx_pixel(int x, int y, unsigned int c) {
    c = dk(c);
    if (x < cx0 || x >= cx1 || y < cy0 || y >= cy1) return;
    B[y * BW + x] = c;
}
void gfx_hline(int x, int y, int w, unsigned int c) { gfx_fill(x, y, w, 1, c); }
void gfx_rect(int x, int y, int w, int h, unsigned int c) {
    if (w <= 0 || h <= 0) return;
    gfx_fill(x, y, w, 1, c);
    gfx_fill(x, y + h - 1, w, 1, c);
    gfx_fill(x, y, 1, h, c);
    gfx_fill(x + w - 1, y, 1, h, c);
}
unsigned int gfx_mix(unsigned int a, unsigned int b, int t) {
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    unsigned int r = 0;
    for (int s = 0; s <= 16; s += 8) {
        int ca = (a >> s) & 255, cb = (b >> s) & 255;
        int v = (ca * (256 - t) + cb * t) >> 8;
        r |= (unsigned int)v << s;
    }
    return r;
}
void gfx_gradient_v(int x, int y, int w, int h, unsigned int c0, unsigned int c1) {
    if (w <= 0 || h <= 0) return;
    int j0 = cy0 - y; if (j0 < 0) j0 = 0;
    int j1 = cy1 - y; if (j1 > h) j1 = h;
    for (int j = j0; j < j1; j++) gfx_fill(x, y + j, w, 1, gfx_mix(c0, c1, h > 1 ? j * 256 / (h - 1) : 0));
}
// one anti-aliased 8x16 letter (alpha 0..15 per pixel, two pixels per byte)
static void aa_char(int x, int y, const unsigned char* a, unsigned int fg, long bg) {
    int r0 = cy0 - y; if (r0 < 0) r0 = 0;
    int r1 = cy1 - y; if (r1 > 16) r1 = 16;
    int c0 = cx0 - x; if (c0 < 0) c0 = 0;
    int c1 = cx1 - x; if (c1 > 8) c1 = 8;
    unsigned int fr = (fg >> 16) & 255, fgc = (fg >> 8) & 255, fb = fg & 255;
    for (int r = r0; r < r1; r++) {
        unsigned int* row = B + (y + r) * BW + x;
        const unsigned char* ar = a + r * 4;
        for (int c = c0; c < c1; c++) {
            unsigned int al = (c & 1) ? (ar[c >> 1] & 15) : (ar[c >> 1] >> 4); al = al * 17; if (al > 255) al = 255;
            if (bg >= 0) {
                unsigned int b = (unsigned int)bg;
                if (al == 0) { row[c] = b; continue; }
                if (al < 255) {
                    unsigned int ia = 255 - al;
                    row[c] = ((((b >> 16) & 255) * ia + fr * al) / 255) << 16 | ((((b >> 8) & 255) * ia + fgc * al) / 255) << 8 | ((b & 255) * ia + fb * al) / 255;
                    continue;
                }
                row[c] = fg; continue;
            }
            if (al == 0) continue;
            if (al >= 250) { row[c] = fg; continue; }
            unsigned int d = row[c], ia = 255 - al;
            row[c] = ((((d >> 16) & 255) * ia + fr * al) / 255) << 16 | ((((d >> 8) & 255) * ia + fgc * al) / 255) << 8 | ((d & 255) * ia + fb * al) / 255;
        }
    }
}
void gfx_char(int x, int y, unsigned char ch, unsigned int fg, long bg) {
    fg = dk(fg); if (bg >= 0) bg = (long)dk((unsigned int)bg);
    if (x >= cx1 || x + 8 <= cx0 || y >= cy1 || y + 16 <= cy0) return;
    if (ch >= 32 && ch < 127) { aa_char(x, y, gfx_font_aa_reg + (ch - 32) * 64, fg, bg); return; }
    const unsigned char* g = SBM->font + ch * 16;
    for (int r = 0; r < 16; r++) {
        int py = y + r;
        if (py < cy0 || py >= cy1) continue;
        unsigned int bits = g[r];
        for (int b = 0; b < 8; b++) {
            int px = x + b;
            if (px < cx0 || px >= cx1) continue;
            if (bits & (0x80 >> b)) B[py * BW + px] = fg;
            else if (bg >= 0) B[py * BW + px] = (unsigned int)bg;
        }
    }
}
void gfx_char_scaled(int x, int y, unsigned char ch, unsigned int fg, int s) {
    if (s < 1 || s > 16) return;
    const unsigned char* g = SBM->font + ch * 16;
    for (int r = 0; r < 16; r++)
        for (int k = 0; k < 8; k++)
            if (g[r] & (0x80 >> k)) gfx_fill(x + k * s, y + r * s, s, s, fg);
}
// a picture (0x00RRGGBB pixels, sw x sh, "sstride" pixels per row) stretched to dw x dh (nearest neighbour), clipped
void gfx_blit_scaled(int dx, int dy, int dw, int dh, const unsigned int* src, int sw, int sh, int sstride) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    static int xmap[SB_MAX_W];
    int i0 = 0, i1 = dw, j0 = 0, j1 = dh;
    if (dx + i0 < cx0) i0 = cx0 - dx;
    if (dy + j0 < cy0) j0 = cy0 - dy;
    if (dx + i1 > cx1) i1 = cx1 - dx;
    if (dy + j1 > cy1) j1 = cy1 - dy;
    if (i1 > SB_MAX_W || i1 - i0 > SB_MAX_W) return;
    for (int i = i0; i < i1; i++) xmap[i] = (int)(((unsigned)i * (unsigned)sw) / (unsigned)dw);
    for (int j = j0; j < j1; j++) {
        const unsigned int* s = src + (int)((unsigned)j * (unsigned)sh / (unsigned)dh) * sstride;
        unsigned int* d = B + (dy + j) * BW + dx;
        for (int i = i0; i < i1; i++) d[i] = s[xmap[i]];
    }
}

// =============================================================================================================
// talking to the kernel
// =============================================================================================================
static inline int sys_call(unsigned num, unsigned arg) {
    int r;
    asm volatile ("int $0x80" : "=a"(r) : "a"(num), "b"(arg) : "memory");
    return r;
}
unsigned int sbx_now() { return SBM->ticks; }

// downloads a file for the engine. The kernel checks the address (same site only), the number of files and their size.
int sbx_fetch_ex(const char* url, unsigned char** data, unsigned int* len, char* mime, int mimemax, unsigned int maxlen) {
    SbxFetch* f = &SBM->fetch;
    *data = 0; *len = 0; mime[0] = 0;
    if (slen(url) >= SBX_URL_MAX - 1 || maxlen > 2u * 1024 * 1024) return WEB_E_NONET;
    unsigned int cap = maxlen + 8;
    unsigned char* buf = (unsigned char*)web_alloc(cap);
    if (!buf) return WEB_E_MEM;
    int i = 0; for (; url[i]; i++) f->url[i] = url[i];
    f->url[i] = 0;
    f->dest = (__UINTPTR_TYPE__)buf; f->cap = cap; f->maxlen = maxlen; f->rc = WEB_E_NONET; f->len = 0; f->mime[0] = 0;
    sys_call(10, (__UINTPTR_TYPE__)f);
    if (f->rc != 0) { web_free(buf); return f->rc; }
    int k = 0; for (; k < mimemax - 1 && f->mime[k]; k++) mime[k] = f->mime[k];
    mime[k] = 0;
    *data = buf; *len = f->len;
    return 0;
}
static bool sbx_visited(const char* url) {
    char* d = SBM->visit_url; int i = 0;
    for (; url[i] && i < SBX_URL_MAX - 1; i++) d[i] = url[i];
    d[i] = 0;
    return sys_call(11, 0) != 0;
}

// =============================================================================================================
// the dispatcher: the kernel starts this program once per command
// =============================================================================================================
static HtmlPage* g_page = 0;

extern "C" void sbx_main() {
    SbxMail* m = SBM;
    if (m->magic != SBX_MAGIC) return;
    m->ret = 0;
    switch (m->cmd) {
    case SBX_INIT:
        heap_init(); g_page = 0; html_visited_cb = sbx_visited; m->ret = 1;
        break;
    case SBX_LOAD:
#ifdef SBX_TEST
        {   // TEST BUILD ONLY: behave like a renderer that an attacker has taken over (url contains "sbxtest=N"), to prove the box holds
            const char* u = m->url; int t = 0;
            for (int i = 0; u[i]; i++) if (u[i] == 's' && u[i+1] == 'b' && u[i+2] == 'x' && u[i+3] == 't' && u[i+4] == 'e' && u[i+5] == 's' && u[i+6] == 't' && u[i+7] == '=') t = u[i+8] - '0';
            volatile unsigned int* kp = (volatile unsigned int*)0x210000;       // the kernel's own code
            if (t == 1) *kp = 0x90909090;                                       // write kernel memory
            if (t == 2) { volatile unsigned int r = *(volatile unsigned int*)0x3F8000; m->ret = (int)r; }   // read the page tables
            if (t == 3) for (;;) {}                                             // loop forever
            if (t == 4) sys_call(3, 0);                                         // a system call it may not use
            if (t == 5) { char b[16]; memset(b, 'A', 400); m->ret = b[3]; }     // stack overflow
            if (t == 6) asm volatile ("cli");                                   // privileged instruction
            if (t == 7) asm volatile ("outb %%al, %%dx" : : "a"(0xFF), "d"(0x64));   // talk to hardware (keyboard controller reset)
            if (t == 8) asm volatile ("mov %0, %%cr3" : : "r"(0x3F8000));       // change the page tables
            if (t == 9) { sys_call(10, 0x210000); }                             // fake download request pointing at kernel memory
            if (t == 10) { volatile unsigned int* f = (volatile unsigned int*)SBM->fetch.url; (void)f; SBM->fetch.dest = 0x210000; SBM->fetch.cap = 4096; SBM->fetch.maxlen = 100; SBM->fetch.url[0]='/'; SBM->fetch.url[1]=0; sys_call(10, (unsigned)&SBM->fetch); *(volatile unsigned int*)0x210000 = 0; }   // download INTO kernel memory
            if (t == 11) { *(volatile unsigned int*)0xFD000000 = 1; }           // the screen memory
            if (t == 49) { volatile unsigned char code[4] = { 0xC3, 0x90, 0x90, 0x90 }; asm volatile ("call *%0" : : "r"(code) : "memory"); }   // 'a': run code from the stack (NX)
            if (t == 50) { *(volatile unsigned char*)SB_HEAP = 0xC3; asm volatile ("call *%0" : : "r"(SB_HEAP) : "memory"); }               // 'b': run code from the heap (NX)
            if (t == 51) { *(volatile unsigned char*)SB_BASE = 0x90; }          // 'c': change the renderer's own code (read-only)
            if (t == 52) { volatile unsigned int r = *(volatile unsigned int*)0x440000; m->ret = (int)r; }   // 'd': read the new page tables
        }
#endif
        if (g_page) { html_free(g_page); g_page = 0; }
        m->url[SBX_URL_MAX - 1] = 0; m->mime[47] = 0;
        if (m->a0 < 0 || (unsigned)m->a0 > SB_IN_MAX) break;
        g_page = html_load(m->url, (const unsigned char*)SB_IN, (unsigned)m->a0, m->mime);
        if (g_page) { m->info = *html_info(g_page); m->ret = 1; }
        break;
    case SBX_FREE:
        if (g_page) { html_free(g_page); g_page = 0; }
        m->ret = 1;
        break;
    case SBX_DRAW:
        if (!g_page || m->a0 <= 0 || m->a1 <= 0 || m->a0 > SB_MAX_W || m->a1 > SB_MAX_H) break;
        B = (unsigned int*)SB_OUT; BW = m->a0; BH = m->a1; cx0 = 0; cy0 = 0; cx1 = BW; cy1 = BH;
        D = m->a3 != 0;                                   // the kernel says whether Dark Pro is on
        html_draw(g_page, 0, 0, BW, BH, m->a2);
        D = false;
        m->ret = 1;
        break;
    case SBX_LINK_AT:
        m->ret = g_page ? html_link_at(g_page, m->a0, m->a1) : -1;
        break;
    case SBX_LINK_URL: {
        m->outstr[0] = 0;
        const char* u = g_page ? html_link_url(g_page, m->a0) : 0;
        if (u) { int i = 0; for (; u[i] && i < SBX_URL_MAX - 1; i++) m->outstr[i] = u[i]; m->outstr[i] = 0; m->ret = 1; }
        break;
    }
    case SBX_FIND_SET:
        m->text[255] = 0;
        m->ret = g_page ? html_find_set(g_page, m->text) : 0;
        break;
    case SBX_FIND_GO:
        m->ret = g_page ? html_find_go(g_page, m->a0) : -1;
        break;
    default:
        break;
    }
}
