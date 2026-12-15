// XIE pixel graphics library (gfxlib). Implements everything in gfx.h.
#include "gfx.h"

extern volatile int mouse_max_x;
extern volatile int mouse_max_y;

bool gfx_ok = false;
int gfx_w = 800, gfx_h = 600;

const unsigned int gfx_pal16[16] = {
    0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
    0x808080, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF
};

// ---- memory helpers (compiler may call these) ----
// Each one is a few lines of inline assembly with NO C loop inside, so even with -O2 the compiler can
// never turn them back into a call to themselves. We copy 4 bytes at a time (movsl), then the 0-3 left-over bytes.
extern "C" void* memcpy(void* d, const void* s, unsigned int n) {
    void* r = d;
    unsigned int words = n >> 2, rest = n & 3;
    asm volatile ("rep movsl" : "+D"(d), "+S"(s), "+c"(words) : : "memory");
    asm volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(rest) : : "memory");
    return r;
}
extern "C" void* memset(void* d, int v, unsigned int n) {
    void* r = d;
    unsigned int b = (unsigned int)v & 255;
    unsigned int pat = b * 0x01010101u;            // the byte repeated 4 times
    unsigned int words = n >> 2, rest = n & 3;
    asm volatile ("rep stosl" : "+D"(d), "+c"(words) : "a"(pat) : "memory");
    asm volatile ("rep stosb" : "+D"(d), "+c"(rest) : "a"(pat) : "memory");
    return r;
}
extern "C" void* memmove(void* d, const void* s, unsigned int n) {
    void* r = d;
    if ((unsigned int)d <= (unsigned int)s || (unsigned int)d >= (unsigned int)s + n) {
        memcpy(d, s, n);
    } else {
        void* dd = (char*)d + n - 1;
        const void* ss = (const char*)s + n - 1;
        asm volatile ("std; rep movsb; cld" : "+D"(dd), "+S"(ss), "+c"(n) : : "memory");
    }
    return r;
}

// ---- port io ----
static inline void gfxi_outb(unsigned short p, unsigned char v) { asm volatile ("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline unsigned char gfxi_inb(unsigned short p) { unsigned char v; asm volatile ("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void gfxi_outl(unsigned short p, unsigned int v) { asm volatile ("outl %0, %1" : : "a"(v), "Nd"(p)); }
static inline unsigned int gfxi_inl(unsigned short p) { unsigned int v; asm volatile ("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void gfxi_outw(unsigned short p, unsigned short v) { asm volatile ("outw %0, %1" : : "a"(v), "Nd"(p)); }
static inline unsigned short gfxi_inw(unsigned short p) { unsigned short v; asm volatile ("inw %1, %0" : "=a"(v) : "Nd"(p)); return v; }

// ---- state ----
static unsigned int* gfxi_back = (unsigned int*)0x2100000;
static volatile unsigned int* gfxi_lfb = 0;
static unsigned char gfxi_font[4096];
static bool gfxi_font_ok = false;
static int gcx0 = 0, gcy0 = 0, gcx1 = 800, gcy1 = 600;   // current clip, x1/y1 exclusive
static int gbx0 = 0, gby0 = 0, gbx1 = 800, gby1 = 600;   // base clip (see "clip" section)
static int gfxi_cx = 400, gfxi_cy = 300;
static bool gfxi_cshow = false;

void gfx_text_font_ready() {}
static void gfxi_build_cursor();

static void gfxi_read_font() {
    // save registers
    gfxi_outb(0x3C4, 2); unsigned char s2 = gfxi_inb(0x3C5);
    gfxi_outb(0x3C4, 4); unsigned char s4 = gfxi_inb(0x3C5);
    gfxi_outb(0x3CE, 4); unsigned char g4 = gfxi_inb(0x3CF);
    gfxi_outb(0x3CE, 5); unsigned char g5 = gfxi_inb(0x3CF);
    gfxi_outb(0x3CE, 6); unsigned char g6 = gfxi_inb(0x3CF);
    // sequencer: only plane 2, sequential addressing
    gfxi_outb(0x3C4, 2); gfxi_outb(0x3C5, 4);
    gfxi_outb(0x3C4, 4); gfxi_outb(0x3C5, 7);
    // graphics controller: read plane 2, no odd/even, map at A0000 64K
    gfxi_outb(0x3CE, 4); gfxi_outb(0x3CF, 2);
    gfxi_outb(0x3CE, 5); gfxi_outb(0x3CF, 0);
    gfxi_outb(0x3CE, 6); gfxi_outb(0x3CF, 0);
    volatile unsigned char* f = (volatile unsigned char*)0xA0000;
    for (int c = 0; c < 256; c++)
        for (int r = 0; r < 16; r++)
            gfxi_font[c * 16 + r] = f[c * 32 + r];
    // restore
    gfxi_outb(0x3C4, 2); gfxi_outb(0x3C5, s2);
    gfxi_outb(0x3C4, 4); gfxi_outb(0x3C5, s4);
    gfxi_outb(0x3CE, 4); gfxi_outb(0x3CF, g4);
    gfxi_outb(0x3CE, 5); gfxi_outb(0x3CF, g5);
    gfxi_outb(0x3CE, 6); gfxi_outb(0x3CF, g6);
    gfxi_font_ok = true;
}

static void bga_write(unsigned short idx, unsigned short v) { gfxi_outw(0x1CE, idx); gfxi_outw(0x1CF, v); }
static unsigned short bga_read(unsigned short idx) { gfxi_outw(0x1CE, idx); return gfxi_inw(0x1CF); }

static unsigned int gfxi_find_lfb() {
    for (unsigned int bus = 0; bus < 4; bus++)
        for (unsigned int dev = 0; dev < 32; dev++) {
            unsigned int a = 0x80000000u | (bus << 16) | (dev << 11);
            gfxi_outl(0xCF8, a);
            unsigned int id = gfxi_inl(0xCFC);
            if ((id & 0xFFFF) == 0x1234 && (id >> 16) == 0x1111) {
                gfxi_outl(0xCF8, a | 0x10);
                return gfxi_inl(0xCFC) & 0xFFFFFFF0u;
            }
        }
    return 0;
}

// ---- optional SSE copy (a faster way to move pixels to the screen) ----
// The CPU can move 16 bytes (4 pixels) per instruction with SSE ("movdqu"). The kernel never turned SSE on, so
// gfx_init() checks (CPUID) that the CPU has it and switches it on. If anything is missing we silently keep the
// old 4-bytes-at-a-time "rep movsl" path. Only the hand-written copy loops below use SSE; the compiler never does.
static bool gfxi_sse = false;
static void gfxi_enable_sse() {
    unsigned int a = 1, b, c, d;
    asm volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    if (!(d & (1u << 25)) || !(d & (1u << 24))) return;      // bit 25 = SSE, bit 24 = FXSR
    unsigned int cr0, cr4;
    asm volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1u << 2);                                       // clear EM: do not emulate the FPU/SSE
    cr0 |= (1u << 1);                                        // set MP
    asm volatile ("mov %0, %%cr0" : : "r"(cr0));
    asm volatile ("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1u << 9) | (1u << 10);                           // OSFXSR + OSXMMEXCPT: operating system supports SSE
    asm volatile ("mov %0, %%cr4" : : "r"(cr4));
    gfxi_sse = true;
}
// Copy n 32-bit words from s to d: 8 words per loop with SSE, the rest with rep movsl.
static inline void gfxi_copy_words(volatile unsigned int* d, const unsigned int* s, unsigned int n) {   // (d may also be an ordinary pointer)
    if (gfxi_sse && n >= 8) {
        unsigned int blocks = n >> 3;
        n &= 7;
        asm volatile (
            "1:\n\t"
            "movdqu (%1), %%xmm0\n\t"
            "movdqu 16(%1), %%xmm1\n\t"
            "movdqu %%xmm0, (%0)\n\t"
            "movdqu %%xmm1, 16(%0)\n\t"
            "add $32, %0\n\t"
            "add $32, %1\n\t"
            "dec %2\n\t"
            "jnz 1b"
            : "+r"(d), "+r"(s), "+r"(blocks) : : "memory", "cc");     // (no xmm clobbers: with -mno-sse the compiler never uses those registers)
    }
    asm volatile ("rep movsl" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
}

// Fill n 32-bit words at d with value c: 8 per loop with SSE (movd+pshufd copy the colour into all 4 slots of xmm0).
static inline void gfxi_fill_words(unsigned int* d, unsigned int n, unsigned int c) {
    if (gfxi_sse && n >= 16) {
        unsigned int blocks = n >> 3;
        n &= 7;
        asm volatile (
            "movd %2, %%xmm0\n\t"
            "pshufd $0, %%xmm0, %%xmm0\n\t"
            "1:\n\t"
            "movdqu %%xmm0, (%0)\n\t"
            "movdqu %%xmm0, 16(%0)\n\t"
            "add $32, %0\n\t"
            "dec %1\n\t"
            "jnz 1b"
            : "+r"(d), "+r"(blocks) : "r"(c) : "memory", "cc");
    }
    asm volatile ("rep stosl" : "+D"(d), "+c"(n) : "a"(c) : "memory");
}

bool gfx_init() {
    gfx_ok = false;
    unsigned short id = bga_read(0);
    if (id < 0xB0C0 || id > 0xB0C5) return false;
    unsigned int base = gfxi_find_lfb();
    if (base == 0) return false;
    gfxi_read_font();
    gfxi_enable_sse();
    bga_write(4, 0);
    bga_write(1, 800);
    bga_write(2, 600);
    bga_write(3, 32);
    bga_write(4, 0x41);
    gfxi_lfb = (volatile unsigned int*)base;
    gfx_w = 800; gfx_h = 600;
    mouse_max_x = 799; mouse_max_y = 599;
    gcx0 = 0; gcy0 = 0; gcx1 = 800; gcy1 = 600;
    gbx0 = 0; gby0 = 0; gbx1 = 800; gby1 = 600;
    gfxi_build_cursor();
    unsigned int* b = gfxi_back;
    unsigned int n = 800 * 600;
    asm volatile ("rep stosl" : "+D"(b), "+c"(n) : "a"(0) : "memory");
    gfx_ok = true;
    return true;
}

// ---- clip ----
// Two rectangles are kept:
//   the BASE clip  (normally the whole screen; the desktop sets it to the "dirty" rectangle it is repainting)
//   the CURRENT clip (what gfx_clip() sets; always inside the base clip)
// gfx_noclip() goes back to the base clip, so even code that calls gfx_noclip() can never draw outside the dirty rectangle.
static void gfxi_set_clip(int x, int y, int w, int h) {
    int x1 = x + w, y1 = y + h;
    if (x < gbx0) x = gbx0;
    if (y < gby0) y = gby0;
    if (x1 > gbx1) x1 = gbx1;
    if (y1 > gby1) y1 = gby1;
    if (x1 < x) x1 = x;          // empty rectangle: keep x1 >= x so nothing is drawn
    if (y1 < y) y1 = y;
    gcx0 = x; gcy0 = y; gcx1 = x1; gcy1 = y1;
}
void gfx_clip(int x, int y, int w, int h) { gfxi_set_clip(x, y, w, h); }
void gfx_noclip() { gcx0 = gbx0; gcy0 = gby0; gcx1 = gbx1; gcy1 = gby1; }
void gfx_set_base_clip(int x, int y, int w, int h) {
    gbx0 = 0; gby0 = 0; gbx1 = 800; gby1 = 600;      // clamp against the real screen first
    gfxi_set_clip(x, y, w, h);
    gbx0 = gcx0; gby0 = gcy0; gbx1 = gcx1; gby1 = gcy1;
}
void gfx_reset_base_clip() {
    gbx0 = 0; gby0 = 0; gbx1 = 800; gby1 = 600;
    gcx0 = 0; gcy0 = 0; gcx1 = 800; gcy1 = 600;
}
void gfx_get_base_clip(int* x, int* y, int* w, int* h) {
    *x = gbx0; *y = gby0; *w = gbx1 - gbx0; *h = gby1 - gby0;
}

// ---- primitives ----
// Fill one horizontal run of n pixels with colour c (rep stosl = "store EAX into [EDI], ECX times").
static inline void gfxi_span(unsigned int* d, unsigned int n, unsigned int c) { gfxi_fill_words(d, n, c); }
void gfx_fill(int x, int y, int w, int h, unsigned int c) {
    int x1 = x + w, y1 = y + h;
    if (x < gcx0) x = gcx0;
    if (y < gcy0) y = gcy0;
    if (x1 > gcx1) x1 = gcx1;
    if (y1 > gcy1) y1 = gcy1;
    if (x >= x1 || y >= y1) return;
    unsigned int n = x1 - x;
    unsigned int* d = gfxi_back + y * 800 + x;
    if (n <= 3) {                                   // very narrow (vertical lines): a plain loop beats the rep setup cost
        for (int j = y; j < y1; j++, d += 800) {
            d[0] = c;
            if (n > 1) d[1] = c;
            if (n > 2) d[2] = c;
        }
        return;
    }
    for (int j = y; j < y1; j++, d += 800) gfxi_span(d, n, c);
}
void gfx_pixel(int x, int y, unsigned int c) {
    if (x < gcx0 || x >= gcx1 || y < gcy0 || y >= gcy1) return;
    gfxi_back[y * 800 + x] = c;
}
unsigned int gfx_getpixel(int x, int y) {
    if (x < 0 || x >= 800 || y < 0 || y >= 600) return 0;
    return gfxi_back[y * 800 + x];
}
void gfx_hline(int x, int y, int w, unsigned int c) { gfx_fill(x, y, w, 1, c); }
void gfx_vline(int x, int y, int h, unsigned int c) { gfx_fill(x, y, 1, h, c); }
void gfx_rect(int x, int y, int w, int h, unsigned int c) {
    if (w <= 0 || h <= 0) return;
    gfx_fill(x, y, w, 1, c);
    gfx_fill(x, y + h - 1, w, 1, c);
    gfx_fill(x, y, 1, h, c);
    gfx_fill(x + w - 1, y, 1, h, c);
}
// 1px frame with separate top-left and bottom-right colours
static void gfxi_frame(int x, int y, int w, int h, unsigned int tl, unsigned int br) {
    if (w <= 0 || h <= 0) return;
    gfx_fill(x, y + h - 1, w, 1, br);
    gfx_fill(x + w - 1, y, 1, h, br);
    gfx_fill(x, y, w - 1, 1, tl);
    gfx_fill(x, y, 1, h - 1, tl);
}
void gfx_bevel(int x, int y, int w, int h, int style) {
    // quick reject: a bevel only touches its own rectangle
    if (x >= gcx1 || x + w <= gcx0 || y >= gcy1 || y + h <= gcy0) return;
    if (style == GFX_RAISED) {
        gfxi_frame(x, y, w, h, C_HILITE, C_DKSHADOW);
        gfxi_frame(x + 1, y + 1, w - 2, h - 2, C_LIGHT, C_SHADOW);
    } else if (style == GFX_SUNKEN) {
        gfxi_frame(x, y, w, h, C_SHADOW, C_HILITE);
        gfxi_frame(x + 1, y + 1, w - 2, h - 2, C_DKSHADOW, C_LIGHT);
    } else if (style == GFX_ETCHED) {
        gfxi_frame(x, y, w, h, C_SHADOW, C_HILITE);
        gfxi_frame(x + 1, y + 1, w - 2, h - 2, C_HILITE, C_SHADOW);
    } else if (style == GFX_BUTTON) {
        gfx_rect(x, y, w, h, C_TEXT);
        gfxi_frame(x + 1, y + 1, w - 2, h - 2, C_HILITE, C_DKSHADOW);
        gfxi_frame(x + 2, y + 2, w - 4, h - 4, C_LIGHT, C_SHADOW);
    } else {
        gfx_rect(x, y, w, h, C_SHADOW);
    }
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
// Horizontal gradient: the colour only depends on the column, so we work it out ONCE per column into a one-row
// buffer and then copy that row down every line (rep movsl) instead of mixing colours for every pixel.
static unsigned int gfxi_rowbuf[800];
void gfx_gradient_h(int x, int y, int w, int h, unsigned int c0, unsigned int c1) {
    if (w <= 0 || h <= 0) return;
    int i0 = gcx0 - x; if (i0 < 0) i0 = 0;               // first visible column (clip hoisted out of the loops)
    int i1 = gcx1 - x; if (i1 > w) i1 = w;               // one past the last visible column
    int j0 = gcy0 - y; if (j0 < 0) j0 = 0;
    int j1 = gcy1 - y; if (j1 > h) j1 = h;
    if (i0 >= i1 || j0 >= j1) return;
    for (int i = i0; i < i1; i++)
        gfxi_rowbuf[i - i0] = gfx_mix(c0, c1, w > 1 ? i * 256 / (w - 1) : 0);
    unsigned int n = i1 - i0;
    unsigned int* d = gfxi_back + (y + j0) * 800 + (x + i0);
    for (int j = j0; j < j1; j++, d += 800) {
        gfxi_copy_words(d, gfxi_rowbuf, n);
    }
}
void gfx_gradient_v(int x, int y, int w, int h, unsigned int c0, unsigned int c1) {
    if (w <= 0 || h <= 0) return;
    int j0 = gcy0 - y; if (j0 < 0) j0 = 0;
    int j1 = gcy1 - y; if (j1 > h) j1 = h;
    for (int j = j0; j < j1; j++)
        gfx_fill(x, y + j, w, 1, gfx_mix(c0, c1, h > 1 ? j * 256 / (h - 1) : 0));
}

// ---- text ----
// Draw one glyph (16 rows of 8 bits). A fast path handles glyphs that are fully inside the clip (almost all of them).
void gfx_char(int x, int y, unsigned char ch, unsigned int fg, long bg) {
    if (!gfxi_font_ok) return;
    if (x >= gcx1 || x + 8 <= gcx0 || y >= gcy1 || y + 16 <= gcy0) return;
    const unsigned char* g = gfxi_font + ch * 16;
    int r0 = gcy0 - y; if (r0 < 0) r0 = 0;
    int r1 = gcy1 - y; if (r1 > 16) r1 = 16;
    unsigned int* row = gfxi_back + (y + r0) * 800 + x;
    if (x >= gcx0 && x + 8 <= gcx1) {                    // whole width visible
        if (bg >= 0) {
            unsigned int b = (unsigned int)bg;
            for (int r = r0; r < r1; r++, row += 800) {
                unsigned int bits = g[r];
                row[0] = (bits & 0x80) ? fg : b;
                row[1] = (bits & 0x40) ? fg : b;
                row[2] = (bits & 0x20) ? fg : b;
                row[3] = (bits & 0x10) ? fg : b;
                row[4] = (bits & 0x08) ? fg : b;
                row[5] = (bits & 0x04) ? fg : b;
                row[6] = (bits & 0x02) ? fg : b;
                row[7] = (bits & 0x01) ? fg : b;
            }
        } else {
            for (int r = r0; r < r1; r++, row += 800) {
                unsigned int bits = g[r];
                if (!bits) continue;                        // empty glyph row (most rows of a space, the gaps in letters)
                if (bits & 0x80) row[0] = fg;
                if (bits & 0x40) row[1] = fg;
                if (bits & 0x20) row[2] = fg;
                if (bits & 0x10) row[3] = fg;
                if (bits & 0x08) row[4] = fg;
                if (bits & 0x04) row[5] = fg;
                if (bits & 0x02) row[6] = fg;
                if (bits & 0x01) row[7] = fg;
            }
        }
        return;
    }
    // slow path: glyph is cut by the left or right clip edge
    for (int r = r0; r < r1; r++, row += 800) {
        unsigned int bits = g[r];
        for (int b = 0; b < 8; b++) {
            int px = x + b;
            if (px < gcx0 || px >= gcx1) continue;
            if (bits & (0x80 >> b)) row[b] = fg;
            else if (bg >= 0) row[b] = (unsigned int)bg;
        }
    }
}
void gfx_text(int x, int y, const char* s, unsigned int fg, long bg) {
    if (y >= gcy1 || y + 16 <= gcy0) return;              // whole line is above/below the clip
    while (*s) {
        if (x >= gcx1) return;                            // everything further right is clipped too
        gfx_char(x, y, (unsigned char)*s, fg, bg);
        x += 8; s++;
    }
}
void gfx_text_bold(int x, int y, const char* s, unsigned int fg, long bg) {
    if (bg >= 0) gfx_fill(x, y, gfx_text_width(s) + 1, 16, (unsigned int)bg);
    gfx_text(x, y, s, fg, -1);
    gfx_text(x + 1, y, s, fg, -1);
}
int gfx_text_width(const char* s) {
    int n = 0;
    while (*s++) n++;
    return n * 8;
}

// ---- sprites ----
void gfx_sprite(int x, int y, const unsigned char* px, int w, int h) {
    int i0 = gcx0 - x; if (i0 < 0) i0 = 0;
    int i1 = gcx1 - x; if (i1 > w) i1 = w;
    int j0 = gcy0 - y; if (j0 < 0) j0 = 0;
    int j1 = gcy1 - y; if (j1 > h) j1 = h;
    if (i0 >= i1 || j0 >= j1) return;
    for (int j = j0; j < j1; j++) {
        const unsigned char* s = px + j * w;
        unsigned int* d = gfxi_back + (y + j) * 800 + x;
        for (int i = i0; i < i1; i++) {
            unsigned char v = s[i];
            if (v != GFX_TRANSP) d[i] = gfx_pal16[v & 15];
        }
    }
}
void gfx_sprite_scaled(int x, int y, const unsigned char* px, int w, int h, int scale) {
    if (scale < 1) return;
    if (x >= gcx1 || x + w * scale <= gcx0 || y >= gcy1 || y + h * scale <= gcy0) return;
    for (int j = 0; j < h; j++) {
        int yy = y + j * scale;
        if (yy >= gcy1 || yy + scale <= gcy0) continue;
        for (int i = 0; i < w; i++) {
            unsigned char v = px[j * w + i];
            if (v == GFX_TRANSP) continue;
            gfx_fill(x + i * scale, yy, scale, scale, gfx_pal16[v & 15]);
        }
    }
}

// ---- screen / cursor ----
#define CUR_W 12
#define CUR_H 19
static const char* const gfxi_cur[CUR_H] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ", "X....X      ",
    "X.....X     ", "X......X    ", "X.......X   ", "X........X  ", "X.........X ", "X......XXXXX",
    "X...X..X    ", "X..X X..X   ", "X.X  X..X   ", "XX    X..X  ", "X     X..X  ", "       X..X ", "       XXX  "
};
// The arrow as two bit masks per row (bit i = column i): black pixels and white pixels. Built once in gfx_init.
static unsigned short gfxi_cur_black[CUR_H], gfxi_cur_white[CUR_H];
static void gfxi_build_cursor() {
    for (int j = 0; j < CUR_H; j++) {
        unsigned int bl = 0, wh = 0;
        for (int i = 0; i < CUR_W; i++) {
            if (gfxi_cur[j][i] == 'X') bl |= 1u << i;
            else if (gfxi_cur[j][i] == '.') wh |= 1u << i;
        }
        gfxi_cur_black[j] = (unsigned short)bl;
        gfxi_cur_white[j] = (unsigned short)wh;
    }
}

// Copy a rectangle of the back buffer to the real screen, one row at a time with rep movsl.
// If the rectangle spans the full screen width, all rows are contiguous in memory and ONE big rep movsl does it.
static void gfxi_copy_rect(int x, int y, int w, int h) {
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > 800) x1 = 800;
    if (y1 > 600) y1 = 600;
    if (x >= x1 || y >= y1) return;
    if (x == 0 && x1 == 800) {
        const unsigned int* s = gfxi_back + y * 800;
        volatile unsigned int* d = gfxi_lfb + y * 800;
        gfxi_copy_words(d, s, (y1 - y) * 800);
        return;
    }
    const unsigned int* s = gfxi_back + y * 800 + x;
    volatile unsigned int* d = gfxi_lfb + y * 800 + x;
    unsigned int n = x1 - x;
    for (int j = y; j < y1; j++, s += 800, d += 800) gfxi_copy_words(d, s, n);
}
static void gfxi_draw_cursor() {
    if (!gfxi_cshow) return;
    int j0 = gfxi_cy < 0 ? -gfxi_cy : 0;
    int j1 = gfxi_cy + CUR_H > 600 ? 600 - gfxi_cy : CUR_H;
    int i0 = gfxi_cx < 0 ? -gfxi_cx : 0;
    int i1 = gfxi_cx + CUR_W > 800 ? 800 - gfxi_cx : CUR_W;
    for (int j = j0; j < j1; j++) {
        volatile unsigned int* row = gfxi_lfb + (gfxi_cy + j) * 800 + gfxi_cx;
        unsigned int bl = gfxi_cur_black[j], wh = gfxi_cur_white[j];
        for (int i = i0; i < i1; i++) {
            if ((bl >> i) & 1) row[i] = 0x000000;
            else if ((wh >> i) & 1) row[i] = 0xFFFFFF;
        }
    }
}
void gfx_flip_rect(int x, int y, int w, int h) {
    if (!gfx_ok) return;
    gfxi_copy_rect(x, y, w, h);
    if (gfxi_cshow && x < gfxi_cx + CUR_W && x + w > gfxi_cx && y < gfxi_cy + CUR_H && y + h > gfxi_cy)
        gfxi_draw_cursor();
}
void gfx_flip() { gfx_flip_rect(0, 0, 800, 600); }
void gfx_cursor_set(int x, int y) {
    if (!gfx_ok) return;
    if (x == gfxi_cx && y == gfxi_cy) return;
    if (gfxi_cshow) gfxi_copy_rect(gfxi_cx, gfxi_cy, CUR_W, CUR_H);
    gfxi_cx = x; gfxi_cy = y;
    gfxi_draw_cursor();
}
void gfx_cursor_show(bool on) {
    if (!gfx_ok) return;
    if (on == gfxi_cshow) return;
    if (!on) gfxi_copy_rect(gfxi_cx, gfxi_cy, CUR_W, CUR_H);
    gfxi_cshow = on;
    if (on) gfxi_draw_cursor();
}
