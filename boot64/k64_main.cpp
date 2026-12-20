// k64_main.cpp - Stage 2a: a tiny 64-bit C++ kernel. It proves the real XIE boot path reaches
// 64-bit C++ code with the screen working. It draws a colour gradient, then text lines.
typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;   // 64-bit number: the 32-bit kernel could not divide these

static u32 *fb;                   // the screen (set in k64_main)
static u32 pitch_px;              // pixels per row
static const u8 *font = (const u8 *)0x6000;   // 8x16 BIOS font that boot.asm saved

static void draw_char(int x, int y, char ch, u32 col) {
    const u8 *g = font + (u8)ch * 16;           // 16 bytes = 16 rows of 8 dots
    for (int r = 0; r < 16; r++)
        for (int c = 0; c < 8; c++)
            if (g[r] & (0x80 >> c)) fb[(y + r) * pitch_px + x + c] = col;
}
static void draw_text(int x, int y, const char *s, u32 col) {
    for (; *s; s++, x += 8) draw_char(x, y, *s, col);
}
static void u64_to_dec(u64 v, char *out) {      // uses native 64-bit divide and modulus
    char t[24]; int n = 0;
    do { t[n++] = '0' + (v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; i++) out[i] = t[n - 1 - i];
    out[n] = 0;
}

extern "C" __attribute__((section(".text.startup"))) void k64_main() {
    if (*(volatile u32 *)0x5F00 != 0x21455856) for (;;) asm volatile("hlt");   // no screen mode
    fb = (u32 *)(u64)*(volatile u32 *)0x5F04;
    pitch_px = *(volatile u32 *)0x5F08 / 4;
    for (u64 y = 0; y < 900; y++)               // gradient: red grows to the right, green downwards
        for (u64 x = 0; x < 1440; x++)
            fb[y * pitch_px + x] = (u32)(((x * 255 / 1440) << 16) | ((y * 255 / 900) << 8) | 0x60);
    draw_text(40, 40, "XIE 64-bit kernel: long mode OK", 0xFFFFFF);
    char b[32], line[80];
    u64 big = 12345678901234567ULL * 100 / 7;   // too big for 32 bits
    u64_to_dec(big, b);
    const char *p = "12345678901234567 * 100 / 7 = "; int n = 0;
    while (*p) line[n++] = *p++;
    for (int i = 0; b[i]; i++) line[n++] = b[i];
    line[n] = 0;
    draw_text(40, 70, line, 0xFFFFFF);
    u32 lo, hi; asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080));
    draw_text(40, 100, (lo & 0x400) ? "EFER.LMA = 1 (the CPU is in 64-bit mode)" : "EFER.LMA = 0 ???", 0xFFFFFF);
    draw_text(40, 130, sizeof(void *) == 8 ? "pointers are 8 bytes" : "pointers are NOT 8 bytes", 0xFFFFFF);
    for (;;) asm volatile("hlt");
}
