// XIE pixel graphics library (gfxlib). Implements everything in gfx.h.
#include "gfx.h"

extern volatile int mouse_max_x;
extern volatile int mouse_max_y;

bool gfx_ok = false;
int gfx_w = GFX_W, gfx_h = GFX_HT;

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
    if ((__UINTPTR_TYPE__)d <= (__UINTPTR_TYPE__)s || (__UINTPTR_TYPE__)d >= (__UINTPTR_TYPE__)s + n) {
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
static unsigned int* gfxi_back = (unsigned int*)0x5800000;       // 1440*900*4 = 5.2 MB, in the free 88..96 MB gap (above the renderer box, below the app boxes)
static volatile unsigned int* gfxi_lfb = 0;
// The real screen can differ from the 1440x900 picture XIE draws:
//   bigger  -> the picture sits in the middle (gfxi_lfb already points at its top-left corner, black around it)
//   smaller -> gfxi_scale: every copy to the screen shrinks the picture (each screen pixel mixes the 4 nearest picture pixels)
//   red-green-blue pixels -> gfxi_rgb: red and blue are swapped on the way
static bool gfxi_scale = false, gfxi_rgb = false;
static int gfxi_sw = GFX_W, gfxi_sh = GFX_HT;           // real screen size in pixels
static int gfxi_xs[GFX_W], gfxi_ys[GFX_HT];             // scaling: for each screen column / row, the picture column / row ...
static unsigned char gfxi_xf[GFX_W], gfxi_yf[GFX_HT];   // ... and how far towards the next one (0..255)
static int gfxi_pitch = GFX_W;                    // pixels per row in the framebuffer (a BIOS mode can pad rows)
static unsigned char gfxi_font[4096];
static bool gfxi_font_ok = false;
static int gcx0 = 0, gcy0 = 0, gcx1 = GFX_W, gcy1 = GFX_HT;   // current clip, x1/y1 exclusive
static int gbx0 = 0, gby0 = 0, gbx1 = GFX_W, gby1 = GFX_HT;   // base clip (see "clip" section)
static int gfxi_cx = GFX_W / 2, gfxi_cy = GFX_HT / 2;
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
    __UINTPTR_TYPE__ cr0, cr4;                               // register-sized
    asm volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ul << 2);                                       // clear EM: do not emulate the FPU/SSE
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

#if defined(__x86_64__)
// Screen memory above 4 GB (common on new PCs): show it at virtual address 4 GB through one extra page directory.
static unsigned long long gfxi_pd[512] __attribute__((aligned(4096)));
static bool gfxi_high_used = false;
static volatile unsigned int* gfxi_map_high(unsigned long long phys, unsigned long long bytes) {
    unsigned long long cr3; asm volatile ("mov %%cr3, %0" : "=r"(cr3));
    unsigned long long* pml4 = (unsigned long long*)(__UINTPTR_TYPE__)(cr3 & ~0xFFFULL);
    unsigned long long* pdpt = (unsigned long long*)(__UINTPTR_TYPE__)(pml4[0] & 0x000FFFFFFFFFF000ULL);
    unsigned long long first = phys & ~0x1FFFFFULL, n = (phys + bytes - first + 0x1FFFFF) >> 21;
    if (n > 512) return 0;
    for (unsigned long long i = 0; i < n; i++) gfxi_pd[i] = (first + (i << 21)) | 0x8BULL | (1ULL << 63);   // present, writable, write-through, 2 MB, no-execute
    pdpt[4] = (unsigned long long)(__UINTPTR_TYPE__)gfxi_pd | 3;
    gfxi_high_used = true;
    asm volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
    return (volatile unsigned int*)(__UINTPTR_TYPE__)(0x100000000ULL + (phys - first));
}
// The kernel builds its own page tables later (init_security). It calls this for each one, so the screen window survives the switch.
extern "C" void gfx_high_install(unsigned long long* pdpt) { if (gfxi_high_used) pdpt[4] = (unsigned long long)(__UINTPTR_TYPE__)gfxi_pd | 3; }
#endif
// Reads the rest of the UEFI screen record (see uefi/xie_efi.c) and prepares centring, shrinking and colour swapping.
static bool gfxi_screen_setup(volatile unsigned int* rec) {
    gfxi_sw = (int)rec[4]; gfxi_sh = (int)rec[5]; gfxi_rgb = (rec[6] & 1) != 0;
    if (gfxi_sw < 640 || gfxi_sh < 480 || gfxi_pitch < gfxi_sw) return false;
    volatile unsigned int* scr;
    unsigned long long bytes = (unsigned long long)gfxi_pitch * 4 * (unsigned)gfxi_sh;
    if (rec[3]) {
#if defined(__x86_64__)
        scr = gfxi_map_high(((unsigned long long)rec[3] << 32) | rec[1], bytes);
        if (!scr) return false;
#else
        (void)bytes; return false;
#endif
    } else scr = (volatile unsigned int*)(__UINTPTR_TYPE__)rec[1];
    for (int y = 0; y < gfxi_sh; y++) for (int x = 0; x < gfxi_sw; x++) scr[y * gfxi_pitch + x] = 0;   // black, also around the picture
    if (gfxi_sw >= GFX_W && gfxi_sh >= GFX_HT) {
        gfxi_lfb = scr + ((gfxi_sh - GFX_HT) / 2) * gfxi_pitch + (gfxi_sw - GFX_W) / 2;
        return true;
    }
    gfxi_scale = true; gfxi_lfb = scr;
    if (gfxi_sw > GFX_W) gfxi_sw = GFX_W;                  // (only one side too small: shrink that side, keep the other)
    if (gfxi_sh > GFX_HT) gfxi_sh = GFX_HT;
    for (int x = 0; x < gfxi_sw; x++) { int p = x * ((GFX_W - 1) * 256 / (gfxi_sw > 1 ? gfxi_sw - 1 : 1)); gfxi_xs[x] = p >> 8; gfxi_xf[x] = (unsigned char)(p & 255); }
    for (int y = 0; y < gfxi_sh; y++) { int p = y * ((GFX_HT - 1) * 256 / (gfxi_sh > 1 ? gfxi_sh - 1 : 1)); gfxi_ys[y] = p >> 8; gfxi_yf[y] = (unsigned char)(p & 255); }
    return true;
}

bool gfx_init() {
    gfx_ok = false;
    // The boot loader asked the BIOS (VBE) for a 1024x768 32-bit mode and left the answer at 0x5F00. This is how it works on real
    // PCs. If there is no such answer (older boot loader, or the BIOS has no such mode) we fall back to the QEMU/Bochs display.
    volatile unsigned int* vbe = (volatile unsigned int*)0x5F00;
    unsigned int base = 0;
    if (vbe[0] == 0x21455856) {
        base = vbe[1];
        gfxi_pitch = (int)(vbe[2] / 4);
        if (vbe[7] == 0x32524353 && !gfxi_screen_setup(vbe)) return false;   // "SCR2": the UEFI loader gave size, colour order, 64-bit address
        const unsigned char* rom = (const unsigned char*)0x6000;       // the BIOS font the loader saved
        for (int i = 0; i < 4096; i++) gfxi_font[i] = rom[i];
        gfxi_font_ok = true;
    } else {
        unsigned short id = bga_read(0);
        if (id < 0xB0C0 || id > 0xB0C5) return false;
        base = gfxi_find_lfb();
        if (base == 0) return false;
        gfxi_read_font();
        bga_write(4, 0);
        bga_write(1, GFX_W);
        bga_write(2, GFX_HT);
        bga_write(3, 32);
        bga_write(4, 0x41);
    }
    gfxi_enable_sse();
    if (!gfxi_lfb) gfxi_lfb = (volatile unsigned int*)(__UINTPTR_TYPE__)base;
    gfx_w = GFX_W; gfx_h = GFX_HT;
    mouse_max_x = GFX_W - 1; mouse_max_y = GFX_HT - 1;
    gcx0 = 0; gcy0 = 0; gcx1 = GFX_W; gcy1 = GFX_HT;
    gbx0 = 0; gby0 = 0; gbx1 = GFX_W; gby1 = GFX_HT;
    gfxi_build_cursor();
    unsigned int* b = gfxi_back;
    unsigned int n = GFX_W * GFX_HT;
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
    gbx0 = 0; gby0 = 0; gbx1 = GFX_W; gby1 = GFX_HT;      // clamp against the real screen first
    gfxi_set_clip(x, y, w, h);
    gbx0 = gcx0; gby0 = gcy0; gbx1 = gcx1; gby1 = gcy1;
}
void gfx_reset_base_clip() {
    gbx0 = 0; gby0 = 0; gbx1 = GFX_W; gby1 = GFX_HT;
    gcx0 = 0; gcy0 = 0; gcx1 = GFX_W; gcy1 = GFX_HT;
}
void gfx_get_base_clip(int* x, int* y, int* w, int* h) {
    *x = gbx0; *y = gby0; *w = gbx1 - gbx0; *h = gby1 - gby0;
}

// ---- Dark Pro colour remap ----
// While gfx_remap is on (the window manager turns it on while an app draws its client area), every colour the app asks for
// is turned into its dark-theme twin: light greys become near-black, dark text becomes silver, strongly coloured things stay.
bool gfx_dark = true;
static bool gfx_remap = false;
void gfx_set_remap(bool on) { gfx_remap = on && gfx_dark; }
static inline unsigned int gfxi_rm(unsigned int c) {
    if (!gfx_remap) return c;
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int lum = (r * 77 + g * 150 + b * 29) >> 8;
    if (mx - mn > 64) {                                           // strong colours (selection blue, red, green) stay; very dark ones are lightened so text stays readable
        if (lum >= 100) return c;
        return (((unsigned)(r + (255 - r) * 140 / 256)) << 16) | (((unsigned)(g + (255 - g) * 140 / 256)) << 8) | (unsigned)(b + (255 - b) * 140 / 256);
    }
    int t = 255 - lum;
    int n = 14 + ((t * t * 55 / 255 + t * 45) / 100) * 198 / 255;  // white -> 14 (near black), light greys stay dark, black -> 212 (silver)
    return ((unsigned)n << 16) | ((unsigned)(n + 2) << 8) | (unsigned)(n + 5);
}

// ---- primitives ----
// Fill one horizontal run of n pixels with colour c (rep stosl = "store EAX into [EDI], ECX times").
static inline void gfxi_span(unsigned int* d, unsigned int n, unsigned int c) { gfxi_fill_words(d, n, c); }
void gfx_fill(int x, int y, int w, int h, unsigned int c) {
    c = gfxi_rm(c);
    int x1 = x + w, y1 = y + h;
    if (x < gcx0) x = gcx0;
    if (y < gcy0) y = gcy0;
    if (x1 > gcx1) x1 = gcx1;
    if (y1 > gcy1) y1 = gcy1;
    if (x >= x1 || y >= y1) return;
    unsigned int n = x1 - x;
    unsigned int* d = gfxi_back + y * GFX_W + x;
    if (n <= 3) {                                   // very narrow (vertical lines): a plain loop beats the rep setup cost
        for (int j = y; j < y1; j++, d += GFX_W) {
            d[0] = c;
            if (n > 1) d[1] = c;
            if (n > 2) d[2] = c;
        }
        return;
    }
    for (int j = y; j < y1; j++, d += GFX_W) gfxi_span(d, n, c);
}
void gfx_pixel(int x, int y, unsigned int c) {
    c = gfxi_rm(c);
    if (x < gcx0 || x >= gcx1 || y < gcy0 || y >= gcy1) return;
    gfxi_back[y * GFX_W + x] = c;
}
unsigned int gfx_getpixel(int x, int y) {
    if (x < 0 || x >= GFX_W || y < 0 || y >= GFX_HT) return 0;
    return gfxi_back[y * GFX_W + x];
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
static unsigned int gfxi_rowbuf[GFX_W];
void gfx_gradient_h(int x, int y, int w, int h, unsigned int c0, unsigned int c1) {
    if (w <= 0 || h <= 0) return;
    int i0 = gcx0 - x; if (i0 < 0) i0 = 0;               // first visible column (clip hoisted out of the loops)
    int i1 = gcx1 - x; if (i1 > w) i1 = w;               // one past the last visible column
    int j0 = gcy0 - y; if (j0 < 0) j0 = 0;
    int j1 = gcy1 - y; if (j1 > h) j1 = h;
    if (i0 >= i1 || j0 >= j1) return;
    for (int i = i0; i < i1; i++)
        gfxi_rowbuf[i - i0] = gfxi_rm(gfx_mix(c0, c1, w > 1 ? i * 256 / (w - 1) : 0));
    unsigned int n = i1 - i0;
    unsigned int* d = gfxi_back + (y + j0) * GFX_W + (x + i0);
    for (int j = j0; j < j1; j++, d += GFX_W) {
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
extern const unsigned char gfx_font_aa_reg[95 * 64];
extern const unsigned char gfx_font_aa_bold[95 * 64];
// alpha-blend one antialiased 8x16 glyph (alpha 0..255 per pixel); bg >= 0 fills the cell first
static void gfxi_aa_char(int x, int y, const unsigned char* a, unsigned int fg, long bg, unsigned int scale = 256) {
    fg = gfxi_rm(fg); if (bg >= 0) bg = (long)gfxi_rm((unsigned int)bg);
    int r0 = gcy0 - y; if (r0 < 0) r0 = 0;
    int r1 = gcy1 - y; if (r1 > 16) r1 = 16;
    int c0 = gcx0 - x; if (c0 < 0) c0 = 0;
    int c1 = gcx1 - x; if (c1 > 8) c1 = 8;
    unsigned int fr = (fg >> 16) & 255, fgc = (fg >> 8) & 255, fb = fg & 255;
    for (int r = r0; r < r1; r++) {
        unsigned int* row = gfxi_back + (y + r) * GFX_W + x;
        const unsigned char* ar = a + r * 4;
        for (int c = c0; c < c1; c++) {
            unsigned int al = (c & 1) ? (ar[c >> 1] & 15) : (ar[c >> 1] >> 4); al = (al * 17 * scale) >> 8; if (al > 255) al = 255;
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
static void gfxi_aa_text(int x, int y, const char* s, unsigned int fg, const unsigned char* set, long bg, unsigned int scale = 256);
void gfx_char(int x, int y, unsigned char ch, unsigned int fg, long bg) {
    if (x >= gcx1 || x + 8 <= gcx0 || y >= gcy1 || y + 16 <= gcy0) return;
    if (ch >= 32 && ch < 127) { gfxi_aa_char(x, y, gfx_font_aa_reg + (ch - 32) * 64, fg, bg); return; }
    if (!gfxi_font_ok) return;
    fg = gfxi_rm(fg); if (bg >= 0) bg = (long)gfxi_rm((unsigned int)bg);
    const unsigned char* g = gfxi_font + ch * 16;
    int r0 = gcy0 - y; if (r0 < 0) r0 = 0;
    int r1 = gcy1 - y; if (r1 > 16) r1 = 16;
    unsigned int* row = gfxi_back + (y + r0) * GFX_W + x;
    if (x >= gcx0 && x + 8 <= gcx1) {                    // whole width visible
        if (bg >= 0) {
            unsigned int b = (unsigned int)bg;
            for (int r = r0; r < r1; r++, row += GFX_W) {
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
            for (int r = r0; r < r1; r++, row += GFX_W) {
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
    for (int r = r0; r < r1; r++, row += GFX_W) {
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
static void gfxi_aa_text(int x, int y, const char* s, unsigned int fg, const unsigned char* set, long bg, unsigned int scale) {
    if (y >= gcy1 || y + 16 <= gcy0) return;
    for (; *s; s++, x += 8) {
        if (x >= gcx1) return;
        unsigned char ch = (unsigned char)*s;
        if (x + 8 <= gcx0) continue;
        if (ch >= 32 && ch < 127) gfxi_aa_char(x, y, set + (ch - 32) * 64, fg, bg, scale);
        else gfx_char(x, y, ch, fg, bg);
    }
}
void gfx_text_bold(int x, int y, const char* s, unsigned int fg, long bg) {
    gfxi_aa_text(x, y, s, fg, gfx_font_aa_bold, bg);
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
        unsigned int* d = gfxi_back + (y + j) * GFX_W + x;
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
    if (x1 > GFX_W) x1 = GFX_W;
    if (y1 > GFX_HT) y1 = GFX_HT;
    if (x >= x1 || y >= y1) return;
    if (gfxi_scale) {                                   // shrink: work out which screen pixels show this part of the picture
        int sx0 = x * gfxi_sw / GFX_W, sx1 = (x1 * gfxi_sw + GFX_W - 1) / GFX_W + 1, sy0 = y * gfxi_sh / GFX_HT, sy1 = (y1 * gfxi_sh + GFX_HT - 1) / GFX_HT + 1;
        if (sx1 > gfxi_sw) sx1 = gfxi_sw;
        if (sy1 > gfxi_sh) sy1 = gfxi_sh;
        for (int j = sy0; j < sy1; j++) {
            const unsigned int* r0 = gfxi_back + gfxi_ys[j] * GFX_W;
            const unsigned int* r1 = gfxi_ys[j] + 1 < GFX_HT ? r0 + GFX_W : r0;
            unsigned int fy = gfxi_yf[j];
            volatile unsigned int* d = gfxi_lfb + j * gfxi_pitch;
            for (int i = sx0; i < sx1; i++) {
                int a = gfxi_xs[i], b = a + 1 < GFX_W ? a + 1 : a;
                unsigned int fx = gfxi_xf[i], c = 0;
                for (int sh = 0; sh <= 16; sh += 8) {        // blue, green, red: mix the 4 neighbours
                    unsigned int top = ((r0[a] >> sh) & 255) * (256 - fx) + ((r0[b] >> sh) & 255) * fx;
                    unsigned int bot = ((r1[a] >> sh) & 255) * (256 - fx) + ((r1[b] >> sh) & 255) * fx;
                    c |= (((top * (256 - fy) + bot * fy) >> 16) & 255) << (gfxi_rgb ? 16 - sh : sh);
                }
                d[i] = c;
            }
        }
        return;
    }
    if (gfxi_rgb) {                                     // red-green-blue screen: swap red and blue on the way
        for (int j = y; j < y1; j++) {
            const unsigned int* s = gfxi_back + j * GFX_W;
            volatile unsigned int* d = gfxi_lfb + j * gfxi_pitch;
            for (int i = x; i < x1; i++) { unsigned int c = s[i]; d[i] = (c & 0xFF00) | ((c >> 16) & 0xFF) | ((c & 0xFF) << 16); }
        }
        return;
    }
    if (x == 0 && x1 == GFX_W && gfxi_pitch == GFX_W) {
        const unsigned int* s = gfxi_back + y * GFX_W;
        volatile unsigned int* d = gfxi_lfb + y * gfxi_pitch;
        gfxi_copy_words(d, s, (y1 - y) * GFX_W);
        return;
    }
    const unsigned int* s = gfxi_back + y * GFX_W + x;
    volatile unsigned int* d = gfxi_lfb + y * gfxi_pitch + x;
    unsigned int n = x1 - x;
    for (int j = y; j < y1; j++, s += GFX_W, d += gfxi_pitch) gfxi_copy_words(d, s, n);   // (rows on the screen are gfxi_pitch apart)
}
static void gfxi_draw_cursor() {
    if (!gfxi_cshow) return;
    int j0 = gfxi_cy < 0 ? -gfxi_cy : 0;
    int j1 = gfxi_cy + CUR_H > GFX_HT ? GFX_HT - gfxi_cy : CUR_H;
    int i0 = gfxi_cx < 0 ? -gfxi_cx : 0;
    int i1 = gfxi_cx + CUR_W > GFX_W ? GFX_W - gfxi_cx : CUR_W;
    int cx = gfxi_cx, cy = gfxi_cy;
    if (gfxi_scale) {                                   // the arrow keeps its size; only its place is shrunk with the picture
        cx = gfxi_cx * gfxi_sw / GFX_W; cy = gfxi_cy * gfxi_sh / GFX_HT;
        if (j1 > gfxi_sh - cy) j1 = gfxi_sh - cy;
        if (i1 > gfxi_sw - cx) i1 = gfxi_sw - cx;
    }
    for (int j = j0; j < j1; j++) {
        volatile unsigned int* row = gfxi_lfb + (cy + j) * gfxi_pitch + cx;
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
    if (gfxi_cshow && x < gfxi_cx + CUR_W * 2 && x + w > gfxi_cx && y < gfxi_cy + CUR_H * 2 && y + h > gfxi_cy)
        gfxi_draw_cursor();
}
void gfx_flip() { gfx_flip_rect(0, 0, GFX_W, GFX_HT); }
void gfx_cursor_set(int x, int y) {
    if (!gfx_ok) return;
    if (x == gfxi_cx && y == gfxi_cy) return;
    if (gfxi_cshow) gfxi_copy_rect(gfxi_cx, gfxi_cy, gfxi_scale ? CUR_W * 2 : CUR_W, gfxi_scale ? CUR_H * 2 : CUR_H);
    gfxi_cx = x; gfxi_cy = y;
    gfxi_draw_cursor();
}
void gfx_cursor_show(bool on) {
    if (!gfx_ok) return;
    if (on == gfxi_cshow) return;
    if (!on) gfxi_copy_rect(gfxi_cx, gfxi_cy, gfxi_scale ? CUR_W * 2 : CUR_W, gfxi_scale ? CUR_H * 2 : CUR_H);
    gfxi_cshow = on;
    if (on) gfxi_draw_cursor();
}


// =====================================================================================================================
// Vista additions
// =====================================================================================================================
#define VW_MIX(s, d, a) ((((((s) & 0xFF00FFu) * (unsigned)(a) + ((d) & 0xFF00FFu) * (unsigned)(256 - (a))) >> 8) & 0xFF00FFu) | \
                         (((((s) & 0x00FF00u) * (unsigned)(a) + ((d) & 0x00FF00u) * (unsigned)(256 - (a))) >> 8) & 0x00FF00u))

void gfx_blend(int x, int y, int w, int h, unsigned int c, int a) {
    int x1 = x + w, y1 = y + h;
    if (x < gcx0) x = gcx0;
    if (y < gcy0) y = gcy0;
    if (x1 > gcx1) x1 = gcx1;
    if (y1 > gcy1) y1 = gcy1;
    if (x >= x1 || y >= y1) return;
    if (a >= 256) { gfx_fill(x, y, x1 - x, y1 - y, c); return; }
    if (a <= 0) return;
    c = gfxi_rm(c);
    for (int j = y; j < y1; j++) {
        unsigned int* d = gfxi_back + j * GFX_W + x;
        for (int i = x; i < x1; i++, d++) *d = VW_MIX(c, *d, a);
    }
}

static const unsigned char vw_round[6] = { 0, 1, 1, 2, 3, 5 };   // pixels cut off the first rows, indexed by radius (largest cut first row)
// insets for corner rows: radius r -> row0 inset, row1 inset ...
static int vw_inset(int r, int row) {
    static const signed char t[6][5] = { {0,0,0,0,0}, {1,0,0,0,0}, {2,1,0,0,0}, {3,1,1,0,0}, {4,2,1,1,0}, {5,3,2,1,1} };
    if (r < 0) r = 0;
    if (r > 5) r = 5;
    if (row >= 5) return 0;
    return t[r][row];
}
void gfx_blend_gv(int x, int y, int w, int h, unsigned int c0, unsigned int c1, int a0, int a1, int top_r, int bot_r) {
    (void)vw_round;
    if (w <= 0 || h <= 0) return;
    int ys = y < gcy0 ? gcy0 : y, ye = y + h > gcy1 ? gcy1 : y + h;
    for (int j = ys; j < ye; j++) {
        int row = j - y;
        int t = h > 1 ? row * 256 / (h - 1) : 0;
        unsigned int c = gfx_mix(c0, c1, t);
        int a = a0 + (a1 - a0) * t / 256;
        int in = 0;
        if (row < 5 && top_r) in = vw_inset(top_r, row);
        int rb = h - 1 - row;
        if (rb < 5 && bot_r) { int i2 = vw_inset(bot_r, rb); if (i2 > in) in = i2; }
        gfx_blend(x + in, j, w - 2 * in, 1, c, a);
    }
}

void gfx_icon(int x, int y, const unsigned int* pal, const unsigned char* px, int w, int h) {
    int j0 = 0, j1 = h, i0 = 0, i1 = w;
    if (x + i0 < gcx0) i0 = gcx0 - x;
    if (y + j0 < gcy0) j0 = gcy0 - y;
    if (x + i1 > gcx1) i1 = gcx1 - x;
    if (y + j1 > gcy1) j1 = gcy1 - y;
    for (int j = j0; j < j1; j++) {
        unsigned int* d = gfxi_back + (y + j) * GFX_W + x + i0;
        const unsigned char* s = px + j * w + i0;
        for (int i = i0; i < i1; i++, d++, s++) {
            unsigned int p = pal[*s];
            unsigned int a = p >> 24;
            if (a == 0) continue;
            if (a >= 250) { *d = p & 0xFFFFFF; continue; }
            a += a >> 7;                                  // 0..255 -> 0..256
            unsigned int sc = p & 0xFFFFFF;
            *d = VW_MIX(sc, *d, a);
        }
    }
}

// Draws a picture (0x00RRGGBB pixels, sw x sh, "sstride" pixels per row) stretched to dw x dh (nearest neighbour). Respects the clip.
void gfx_blit_scaled(int dx, int dy, int dw, int dh, const unsigned int* src, int sw, int sh, int sstride) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    static int xmap[GFX_W];
    int i0 = 0, i1 = dw, j0 = 0, j1 = dh;
    if (dx + i0 < gcx0) i0 = gcx0 - dx;
    if (dy + j0 < gcy0) j0 = gcy0 - dy;
    if (dx + i1 > gcx1) i1 = gcx1 - dx;
    if (dy + j1 > gcy1) j1 = gcy1 - dy;
    if (i1 > GFX_W) i1 = GFX_W;
    for (int i = i0; i < i1; i++) xmap[i] = (int)(((unsigned)i * (unsigned)sw) / (unsigned)dw);
    for (int j = j0; j < j1; j++) {
        const unsigned int* s = src + (int)((unsigned)j * (unsigned)sh / (unsigned)dh) * sstride;
        unsigned int* d = gfxi_back + (dy + j) * GFX_W + dx;
        for (int i = i0; i < i1; i++) d[i] = s[xmap[i]];
    }
}

void gfx_text_glow(int x, int y, const char* s, unsigned int fg) {
    // soft 1px drop shadow (~35% dark) instead of a hard halo
    gfxi_aa_text(x + 1, y + 1, s, 0x0A1A2C, gfx_font_aa_reg, -1, 90);
    gfx_text(x, y, s, fg, -1);
}

// ---- wallpaper: an "aurora" drawn once at 1/4 size, stretched to full size with bilinear smoothing ----
#define WP_Q 4
#define WP_W (GFX_W / WP_Q)
#define WP_H (GFX_HT / WP_Q)
static unsigned int* gfxi_wall = (unsigned int*)0x7800000;       // GFX_W*GFX_HT*4 bytes (5.2 MB) at 120 MB, above the app boxes (needs the 128 MB the PC is started with)
static unsigned char* const wp_small = (unsigned char*)0x7E00000;     // 360*225*3 bytes, at 126 MB

static int wp_glow(int dx, int dy, int r) {                       // 0..256, smooth round falloff
    int d2 = dx * dx + dy * dy, r2 = r * r;
    if (d2 >= r2) return 0;
    int t = 256 - (d2 * 256) / r2;
    return (t * t) >> 8;
}
static int wp_abs(int v) { return v < 0 ? -v : v; }
static bool wp_done = false;
static void wp_aurora() {
    for (int y = 0; y < WP_H; y++) {
        for (int x = 0; x < WP_W; x++) {
            int r = 6 + (y * 6) / WP_H, g = 20 + (y * 40) / WP_H, b = 36 + (y * 34) / WP_H;     // dark blue-teal vertical gradient
            int t;
            int ux = x * 256 / WP_W, uy = y * 192 / WP_H;                          // the picture is designed on a 256 x 192 grid; scale it to any screen size
            t = wp_glow(ux - 55, uy - 175, 150) * 200 / 256;  r += t * 70 / 256;  g += t * 230 / 256;  b += t * 160 / 256;   // green glow bottom left
            t = wp_glow(ux - 205, uy - 15, 125) * 150 / 256;  r += t * 40 / 256;  g += t * 110 / 256;  b += t * 220 / 256;   // blue glow top right
            t = wp_glow(ux - 150, uy - 115, 95) * 100 / 256;  r += t * 30 / 256;  g += t * 170 / 256;  b += t * 170 / 256;   // teal glow centre
            // two soft light streaks
            int d = wp_abs(90 * ux + 256 * (uy - 150)) / 271;                       // distance to the line (0,150)-(256,60)
            if (d < 16) { t = 256 - d * 16; t = (t * t) >> 8; t = t * 70 / 256; int fade = 256 - wp_abs(ux - 110) * 256 / 190; if (fade < 0) fade = 0; t = t * fade / 256; r += t * 120 / 256; g += t * 255 / 256; b += t * 220 / 256; }
            d = wp_abs(70 * ux + 256 * (uy - 120)) / 265;
            if (d < 10) { t = 256 - d * 25; t = (t * t) >> 8; t = t * 45 / 256; int fade = 256 - wp_abs(ux - 170) * 256 / 170; if (fade < 0) fade = 0; t = t * fade / 256; r += t * 90 / 256; g += t * 220 / 256; b += t * 255 / 256; }
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            unsigned char* p = wp_small + (y * WP_W + x) * 3;
            p[0] = (unsigned char)r; p[1] = (unsigned char)g; p[2] = (unsigned char)b;
        }
    }
    for (int y = 0; y < GFX_HT; y++) {
        int sy = (y - WP_Q / 2 + WP_Q * 64) / WP_Q - 64;                         // source row above (can be -1)
        int fy = ((y - WP_Q / 2 + WP_Q * 64) % WP_Q) * 64;                       // 0..192 weight of the lower row
        int sy1 = sy + 1;
        if (sy < 0) sy = 0;
        if (sy1 < 0) sy1 = 0;
        if (sy >= WP_H) sy = WP_H - 1;
        if (sy1 >= WP_H) sy1 = WP_H - 1;
        unsigned int* d = gfxi_wall + y * GFX_W;
        for (int x = 0; x < GFX_W; x++) {
            int sx = (x - WP_Q / 2 + WP_Q * 64) / WP_Q - 64;
            int fx = ((x - WP_Q / 2 + WP_Q * 64) % WP_Q) * 64;
            int sx1 = sx + 1;
            if (sx < 0) sx = 0;
            if (sx1 < 0) sx1 = 0;
            if (sx >= WP_W) sx = WP_W - 1;
            if (sx1 >= WP_W) sx1 = WP_W - 1;
            const unsigned char* p00 = wp_small + (sy * WP_W + sx) * 3;
            const unsigned char* p10 = wp_small + (sy * WP_W + sx1) * 3;
            const unsigned char* p01 = wp_small + (sy1 * WP_W + sx) * 3;
            const unsigned char* p11 = wp_small + (sy1 * WP_W + sx1) * 3;
            unsigned int c = 0;
            for (int k = 0; k < 3; k++) {
                int top = p00[k] * (256 - fx) + p10[k] * fx;
                int bot = p01[k] * (256 - fx) + p11[k] * fx;
                int v = (top * (256 - fy) + bot * fy) >> 16;
                c |= (unsigned int)v << (16 - 8 * k);
            }
            d[x] = c;
        }
    }
}

const unsigned char* gfx_font_bits(unsigned char ch);
static void wp_dark() {                                          // Dark Pro wallpaper: near-black radial gradient + a huge faint XIE
    for (int y = 0; y < GFX_HT; y++) {
        unsigned int* d = gfxi_wall + y * GFX_W;
        for (int x = 0; x < GFX_W; x++) {
            int dx = (x - GFX_W / 2) / 2, dy = (y - GFX_HT * 2 / 5) / 2;
            int g = wp_glow(dx, dy, 460) * 14 / 256;                // 0..14 of extra light in the middle
            d[x] = ((unsigned)(11 + g) << 16) | ((unsigned)(13 + g) << 8) | (unsigned)(16 + g + g / 4);
        }
    }
    const int S = 18, LW = 8 * S, GAP = 28, tw = 3 * LW + 2 * GAP;   // each letter is 8x16 blocks of 18 px
    int ox = (GFX_W - tw) / 2, oy = (GFX_HT - 16 * S) / 2 - 10;
    static const unsigned char word[3] = { 'X', 'I', 'E' };
    int r0 = 15, r1 = 0;                                             // first and last pixel row of a capital letter (taken from the E)
    { const unsigned char* ge = gfx_font_bits('E'); for (int r = 0; r < 16; r++) if (ge[r]) { if (r < r0) r0 = r; if (r > r1) r1 = r; } }
    for (int k = 0; k < 3; k++) {
        const unsigned char* gl = gfx_font_bits(word[k]);
        for (int r = 0; r < 16; r++) for (int b = 0; b < 8; b++) {
            bool on = (gl[r] & (0x80 >> b)) != 0;
            if (k == 1) on = (r >= r0 && r <= r1 && (b == 3 || b == 4));   // the I is a plain straight bar (no top or bottom serifs)
            if (!on) continue;
            for (int j = 0; j < S; j++) {
                unsigned int* d = gfxi_wall + (oy + r * S + j) * GFX_W + ox + k * (LW + GAP) + b * S;
                for (int i = 0; i < S; i++) { unsigned int c = d[i]; d[i] = c + 0x060606u; }
            }
        }
    }
}
void gfx_wallpaper_make() {                                      // the default wallpaper (once, at start-up)
    if (wp_done) return;
    wp_done = true;
    if (gfx_dark) wp_dark(); else wp_aurora();
}
// Wallpaper presets: 0 = aurora, 1..5 = smooth colour gradients with a soft glow
static const unsigned int wp_top[6] = { 0, 0x0A2A6A, 0x083A22, 0x2A0F5A, 0x2B1055, 0x14181E };
static const unsigned int wp_bot[6] = { 0, 0x58A8F5, 0x6FD08A, 0xC07AE0, 0xFF9A55, 0x56627A };
void gfx_wallpaper_set_preset(int p) {
    wp_done = true;
    if (p <= 0 || p > 5) { if (gfx_dark) wp_dark(); else wp_aurora(); return; }
    unsigned int t = wp_top[p], b = wp_bot[p];
    for (int y = 0; y < GFX_HT; y++) {
        int f = y * 256 / GFX_HT;
        unsigned int base = 0;
        for (int k = 0; k < 3; k++) {
            int sh = 16 - 8 * k;
            int v = (int)((t >> sh) & 255) * (256 - f) / 256 + (int)((b >> sh) & 255) * f / 256;
            base |= (unsigned)v << sh;
        }
        unsigned int* d = gfxi_wall + y * GFX_W;
        for (int x = 0; x < GFX_W; x++) {
            int dx = (x - GFX_W * 3 / 4) / 2, dy = (y - GFX_HT / 4) / 2;                  // glow near the top right
            int g = wp_glow(dx, dy, 330) * 70 / 256;
            unsigned int c = 0;
            for (int k = 0; k < 3; k++) {
                int sh = 16 - 8 * k;
                int v = (int)((base >> sh) & 255) + g;
                if (v > 255) v = 255;
                c |= (unsigned)v << sh;
            }
            d[x] = c;
        }
    }
}
// A picture as wallpaper: scaled to cover the screen (the extra part is cut off at the edges)
void gfx_wallpaper_from_pixels(const unsigned int* src, int w, int h, int stride) {
    if (w < 1 || h < 1) return;
    wp_done = true;
    bool by_height = (w * GFX_HT > h * GFX_W);                                           // picture is wider than the screen
    int ox = 0, oy = 0;
    if (by_height) ox = (w - GFX_W * h / GFX_HT) / 2; else oy = (h - GFX_HT * w / GFX_W) / 2;
    for (int y = 0; y < GFX_HT; y++) {
        int sy = by_height ? y * h / GFX_HT : oy + y * w / GFX_W;
        if (sy >= h) sy = h - 1;
        const unsigned int* row = src + sy * stride;
        unsigned int* d = gfxi_wall + y * GFX_W;
        for (int x = 0; x < GFX_W; x++) {
            int sx = by_height ? ox + x * h / GFX_HT : x * w / GFX_W;
            if (sx >= w) sx = w - 1;
            d[x] = row[sx];
        }
    }
}
void gfx_wallpaper_blit(int x, int y, int w, int h) {
    int x1 = x + w, y1 = y + h;
    if (x < gcx0) x = gcx0;
    if (y < gcy0) y = gcy0;
    if (x1 > gcx1) x1 = gcx1;
    if (y1 > gcy1) y1 = gcy1;
    if (x >= x1 || y >= y1) return;
    unsigned int n = x1 - x;
    for (int j = y; j < y1; j++) gfxi_copy_words(gfxi_back + j * GFX_W + x, gfxi_wall + j * GFX_W + x, n);
}

// one font glyph drawn s times bigger (s x s blocks), for big letters on the log-on avatars
// the 16 bytes (one per row, bit 7 = leftmost pixel) of an 8x16 glyph, for apps that draw text into their own pictures (Video Editor)
const unsigned char* gfx_font_bits(unsigned char ch) { return gfxi_font + ch * 16; }

void gfx_char_scaled(int x, int y, unsigned char ch, unsigned int fg, int s) {
    const unsigned char* g = gfxi_font + ch * 16;
    for (int r = 0; r < 16; r++)
        for (int k = 0; k < 8; k++)
            if (g[r] & (0x80 >> k)) gfx_fill(x + k * s, y + r * s, s, s, fg);
}
