// k64_main.cpp - the 64-bit XIE test kernel. Stage 2: interrupts, mouse, heap, console, disk.
// Builds on Stage 2a (long mode + screen). Everything here is written from scratch: no libraries.
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

static u32 *fb;                   // the screen
static u32 pitch_px;              // pixels per row
static const u8 *font = (const u8 *)0x6000;   // 8x16 BIOS font saved by boot.asm

// ---------- ports: how the CPU talks to chips ----------
static inline void outb(u16 port, u8 v) { asm volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline u8 inb(u16 port) { u8 v; asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline u16 inw(u16 port) { u16 v; asm volatile("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }

// ---------- drawing ----------
static void draw_char(int x, int y, char ch, u32 col) {
    const u8 *g = font + (u8)ch * 16;
    for (int r = 0; r < 16; r++)
        for (int c = 0; c < 8; c++)
            if (g[r] & (0x80 >> c)) fb[(y + r) * pitch_px + x + c] = col;
}
static void draw_text(int x, int y, const char *s, u32 col) {
    for (; *s; s++, x += 8) draw_char(x, y, *s, col);
}
static void fill_rect(int x, int y, int w, int h, u32 col) {
    for (int r = 0; r < h; r++)
        for (int c = 0; c < w; c++) fb[(y + r) * pitch_px + x + c] = col;
}
static int u64_to_dec(u64 v, char *out) {
    char t[24]; int n = 0;
    do { t[n++] = '0' + (v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; i++) out[i] = t[n - 1 - i];
    out[n] = 0; return n;
}
static void u64_to_hex(u64 v, char *out) {
    for (int i = 0; i < 16; i++) out[i] = "0123456789ABCDEF"[(v >> (60 - 4 * i)) & 15];
    out[16] = 0;
}
static int append(char *dst, int n, const char *s) { while (*s) dst[n++] = *s++; dst[n] = 0; return n; }
static int append_dec(char *dst, int n, u64 v) { return n + u64_to_dec(v, dst + n); }
static int append_hex8(char *dst, int n, u8 v) {            // two hex digits
    dst[n++] = "0123456789ABCDEF"[v >> 4]; dst[n++] = "0123456789ABCDEF"[v & 15]; dst[n] = 0; return n;
}

// ---------- the console: the last 8 lines of text, drawn in a box ----------
static char con_lines[8][96];
static int con_count;
static void con_print(const char *s) {
    if (con_count == 8) {                                    // full: scroll everything up one line
        for (int i = 1; i < 8; i++) for (int j = 0; j < 96; j++) con_lines[i - 1][j] = con_lines[i][j];
        con_count = 7;
    }
    int j = 0; while (s[j] && j < 90) { con_lines[con_count][j] = s[j]; j++; }
    con_lines[con_count][j] = 0; con_count++;
}
static void con_draw() {
    fill_rect(40, 250, 700, 8 * 20 + 12, 0x101010);
    for (int i = 0; i < con_count; i++) draw_text(48, 256 + i * 20, con_lines[i], 0x80FF80);
}

// ---------- the heap: memory we can hand out and take back (kmalloc / kfree) ----------
struct Blk { u64 size; u64 used; };                          // 16-byte header in front of every piece
static Blk *heap_start;
static u64 heap_end;
static void heap_init() {
    heap_start = (Blk *)0x1000000;                           // 16 MB .. 32 MB is the heap
    heap_end = 0x2000000;
    heap_start->size = 0x1000000 - sizeof(Blk);              // at first: one big free piece
    heap_start->used = 0;
}
static void *kmalloc(u64 n) {
    n = (n + 15) & ~15ULL;                                   // round up to a multiple of 16
    for (Blk *b = heap_start; (u64)b < heap_end; b = (Blk *)((u8 *)b + sizeof(Blk) + b->size)) {
        if (b->used || b->size < n) continue;                // taken, or too small: look at the next piece
        if (b->size >= n + sizeof(Blk) + 16) {               // plenty left over: split the piece in two
            Blk *rest = (Blk *)((u8 *)b + sizeof(Blk) + n);
            rest->size = b->size - n - sizeof(Blk); rest->used = 0;
            b->size = n;
        }
        b->used = 1;
        return (u8 *)b + sizeof(Blk);
    }
    return 0;                                                // out of memory
}
static void kfree(void *p) {
    if (!p) return;
    ((Blk *)((u8 *)p - sizeof(Blk)))->used = 0;
    for (Blk *c = heap_start; (u64)c < heap_end;) {          // glue neighbouring free pieces together
        Blk *nx = (Blk *)((u8 *)c + sizeof(Blk) + c->size);
        if (!c->used && (u64)nx < heap_end && !nx->used) c->size += sizeof(Blk) + nx->size;
        else c = nx;
    }
}

// ---------- the disk: ATA PIO, our own driver (no BIOS) ----------
static bool ata_read(u32 lba, void *buf) {                   // reads one 512-byte sector
    for (int i = 0; i < 100000 && (inb(0x1F7) & 0x80); i++) {}     // wait while the drive is busy
    outb(0x1F6, 0xE0 | ((lba >> 24) & 0x0F));                // first drive, LBA mode, top 4 bits of the sector number
    outb(0x1F2, 1);                                          // how many sectors
    outb(0x1F3, lba & 0xFF); outb(0x1F4, (lba >> 8) & 0xFF); outb(0x1F5, (lba >> 16) & 0xFF);
    outb(0x1F7, 0x20);                                       // command: read sectors
    bool ready = false;
    for (int i = 0; i < 1000000 && !ready; i++) {
        u8 s = inb(0x1F7);
        if (s & 0x21) return false;                          // error bits
        if (!(s & 0x80) && (s & 0x08)) ready = true;         // not busy and data ready
    }
    if (!ready) return false;
    u16 *p = (u16 *)buf;
    for (int i = 0; i < 256; i++) p[i] = inw(0x1F0);         // 256 words = 512 bytes
    return true;
}

// ---------- the interrupt table ----------
struct IdtGate { u16 lo; u16 sel; u8 ist; u8 type; u16 mid; u32 hi; u32 zero; } __attribute__((packed));
struct IdtPtr { u16 limit; u64 base; } __attribute__((packed));
static IdtGate idt[256];
static IdtPtr idtr;
extern "C" u64 isr_table[32];
extern "C" void isr_ignore();
extern "C" void irq0_stub();
extern "C" void irq1_stub();
extern "C" void irq12_stub();

static void set_gate(int n, u64 handler) {
    idt[n].lo = (u16)(handler & 0xFFFF);
    idt[n].sel = 0x08;
    idt[n].ist = 0;
    idt[n].type = 0x8E;
    idt[n].mid = (u16)((handler >> 16) & 0xFFFF);
    idt[n].hi = (u32)(handler >> 32);
    idt[n].zero = 0;
}

static volatile u64 ticks;
static volatile u8 last_scan;
static volatile u8 key_new;
static volatile int mx, my;           // mouse position
static volatile u8 mbtn;              // mouse buttons (bit 0 = left)
static u8 mpk[3];                     // the 3 bytes of one mouse packet
static int mpi;                       // how many of them have arrived

extern "C" void irq0_handler() { ticks++; outb(0x20, 0x20); }
extern "C" void irq1_handler() { last_scan = inb(0x60); key_new = 1; outb(0x20, 0x20); }
extern "C" void irq12_handler() {
    u8 d = inb(0x60);
    if (mpi == 0 && !(d & 8)) { /* bit 3 is always set in the first byte: otherwise we are out of step */ }
    else {
        mpk[mpi++] = d;
        if (mpi == 3) {
            mpi = 0;
            int dx = mpk[1], dy = mpk[2];
            if (mpk[0] & 0x10) dx -= 256;                    // sign bits: movement can be negative
            if (mpk[0] & 0x20) dy -= 256;
            int nx = mx + dx, ny = my - dy;                  // screen y grows downwards, mouse y upwards
            if (nx < 0) nx = 0; if (nx > 1428) nx = 1428;
            if (ny < 0) ny = 0; if (ny > 888) ny = 888;
            mx = nx; my = ny; mbtn = mpk[0] & 7;
        }
    }
    outb(0xA0, 0x20); outb(0x20, 0x20);                      // tell both PIC chips we are done
}

extern "C" void exc_handler(u64 vec, u64 err, u64 rip) {
    fill_rect(40, 700, 700, 72, 0xA00000);
    char b[64], h[20]; int n = 0;
    n = append(b, n, "EXCEPTION "); append_dec(b, n, vec);
    draw_text(52, 708, b, 0xFFFFFF);
    n = append(b, 0, "error code "); append_dec(b, n, err);
    draw_text(52, 728, b, 0xFFFFFF);
    u64_to_hex(rip, h); n = append(b, 0, "at address 0x"); append(b, n, h);
    draw_text(52, 748, b, 0xFFFFFF);
    for (;;) asm volatile("hlt");
}

static const char scan_map[58] = {
    0, 0, '1','2','3','4','5','6','7','8','9','0','-','=', 8,
    9, 'q','w','e','r','t','y','u','i','o','p','[',']', 10, 0,
    'a','s','d','f','g','h','j','k','l',';','\'','`', 0, '\\',
    'z','x','c','v','b','n','m',',','.','/', 0, '*', 0, ' ' };

// ---------- the mouse chip (PS/2) ----------
static void ps2_wait_in()  { for (int i = 0; i < 100000; i++) if (!(inb(0x64) & 2)) return; }   // can we send?
static bool ps2_wait_out() { for (int i = 0; i < 100000; i++) if (inb(0x64) & 1) return true; return false; }  // is there an answer?
static bool mouse_write(u8 v) {                              // send a byte to the mouse, wait for its "ok" (0xFA)
    ps2_wait_in(); outb(0x64, 0xD4);                         // 0xD4 = "the next byte is for the mouse"
    ps2_wait_in(); outb(0x60, v);
    return ps2_wait_out() && inb(0x60) == 0xFA;
}
static bool mouse_init() {
    while (inb(0x64) & 1) inb(0x60);                         // throw away anything waiting
    ps2_wait_in(); outb(0x64, 0xA8);                         // switch the mouse port on
    ps2_wait_in(); outb(0x64, 0x20);                         // read the chip's settings
    if (!ps2_wait_out()) return false;
    u8 cfg = inb(0x60);
    cfg |= 2; cfg &= ~0x20;                                  // allow mouse interrupts, switch the mouse clock on
    ps2_wait_in(); outb(0x64, 0x60);
    ps2_wait_in(); outb(0x60, cfg);
    bool ok = mouse_write(0xF6);                             // default settings
    ok = mouse_write(0xF4) && ok;                            // start sending movement
    return ok;
}

// ---------- the mouse arrow: saves the pixels under it so it can be taken away again ----------
static u32 under[12 * 12];
static int cur_x, cur_y;                                     // where it is drawn now (-1 = not drawn)
static void hide_cursor() {
    if (cur_x < 0) return;
    for (int r = 0; r < 12; r++) for (int c = 0; c < 12; c++) fb[(cur_y + r) * pitch_px + cur_x + c] = under[r * 12 + c];
    cur_x = -1;
}
static void show_cursor(int x, int y, bool pressed) {
    cur_x = x; cur_y = y;
    for (int r = 0; r < 12; r++) for (int c = 0; c < 12; c++) under[r * 12 + c] = fb[(y + r) * pitch_px + x + c];
    for (int r = 0; r < 12; r++) for (int c = 0; c < 12; c++) {
        bool edge = (r == 0 || c == 0 || r == 11 || c == 11);
        fb[(y + r) * pitch_px + x + c] = edge ? 0x000000 : (pressed ? 0xFF4040 : 0xFFFFFF);
    }
}

static void setup_interrupts() {
    for (int i = 0; i < 256; i++) set_gate(i, (u64)isr_ignore);
    for (int i = 0; i < 32; i++) set_gate(i, isr_table[i]);
    set_gate(0x20, (u64)irq0_stub);
    set_gate(0x21, (u64)irq1_stub);
    set_gate(0x2C, (u64)irq12_stub);
    idtr.limit = sizeof(idt) - 1;
    idtr.base = (u64)idt;
    asm volatile("lidt %0" : : "m"(idtr));
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 0x20); outb(0xA1, 0x28);
    outb(0x21, 0x04); outb(0xA1, 0x02);
    outb(0x21, 0x01); outb(0xA1, 0x01);
    outb(0x21, 0xF8); outb(0xA1, 0xEF);       // allow timer (0), keyboard (1), the link to chip 2 (2) and the mouse (12)
    outb(0x43, 0x36);
    outb(0x40, 11931 & 0xFF); outb(0x40, 11931 >> 8);
}

extern "C" __attribute__((section(".text.startup"))) void k64_main() {
    if (*(volatile u32 *)0x5F00 != 0x21455856) for (;;) asm volatile("hlt");
    fb = (u32 *)(u64)*(volatile u32 *)0x5F04;
    pitch_px = *(volatile u32 *)0x5F08 / 4;
    ticks = 0; last_scan = 0; key_new = 0; mx = 720; my = 450; mbtn = 0; mpi = 0; con_count = 0; cur_x = -1;
    for (u64 y = 0; y < 900; y++)
        for (u64 x = 0; x < 1440; x++)
            fb[y * pitch_px + x] = (u32)(((x * 255 / 1440) << 16) | ((y * 255 / 900) << 8) | 0x60);
    draw_text(40, 40, "XIE 64-bit kernel: interrupts, mouse, heap, disk", 0xFFFFFF);
    draw_text(40, 70, "Type, move and click the mouse. Esc crashes the CPU on purpose (crash report test).", 0xFFFFFF);

    char b[96]; int n;
    // heap test: allocate three pieces, free the middle one, ask for something that fits in the hole
    heap_init();
    u8 *a = (u8 *)kmalloc(100), *bb = (u8 *)kmalloc(5000), *c = (u8 *)kmalloc(100);
    for (int i = 0; i < 100; i++) a[i] = 0xAB;
    kfree(bb);
    u8 *d = (u8 *)kmalloc(4000);
    bool pattern = true; for (int i = 0; i < 100; i++) if (a[i] != 0xAB) pattern = false;
    n = append(b, 0, "heap: pieces at 0x"); { char h[20]; u64_to_hex((u64)a, h); n = append(b, n, h + 8); }
    n = append(b, n, " and 0x"); { char h[20]; u64_to_hex((u64)c, h); n = append(b, n, h + 8); }
    n = append(b, n, d == bb ? ", freed hole reused: yes" : ", freed hole reused: NO");
    n = append(b, n, pattern ? ", data intact" : ", DATA BROKEN");
    con_print(b);
    kfree(a); kfree(c); kfree(d);

    // disk test: read two sectors of the boot disk with our own driver
    u8 *sec = (u8 *)kmalloc(512);
    if (ata_read(0, sec)) {
        n = append(b, 0, "disk: sector 0 ends with "); n = append_hex8(b, n, sec[510]); n = append(b, n, " "); n = append_hex8(b, n, sec[511]);
        n = append(b, n, (sec[510] == 0x55 && sec[511] == 0xAA) ? " = boot signature OK" : " = WRONG");
    } else n = append(b, 0, "disk: read of sector 0 FAILED");
    con_print(b);
    if (ata_read(9, sec)) {
        n = append(b, 0, "disk: sector 9 (the 64-bit kernel) starts with");
        for (int i = 0; i < 6; i++) { n = append(b, n, " "); n = append_hex8(b, n, sec[i]); }
    } else n = append(b, 0, "disk: read of sector 9 FAILED");
    con_print(b);
    kfree(sec);

    bool mok = mouse_init();
    con_print(mok ? "mouse: ready" : "mouse: not found");
    setup_interrupts();
    con_draw();
    asm volatile("sti");
    char typed[64]; int tlen = 0; typed[0] = 0;
    u64 shown_secs = ~0ULL; u32 keys = 0; u8 prev_btn = 0; bool first = true;
    for (;;) {
        u64 secs = ticks / 100;
        bool redraw = (secs != shown_secs) || first, conred = false;
        if (key_new) {
            u8 sc = last_scan; key_new = 0; if (!(sc & 0x80)) keys++; redraw = true;
            if (sc == 0x01) asm volatile("ud2");
            if (sc < 58 && scan_map[sc]) {
                char ch = scan_map[sc];
                if (ch == 8) { if (tlen) typed[--tlen] = 0; }
                else if (ch >= 32 && tlen < 60) { typed[tlen++] = ch; typed[tlen] = 0; }
            }
        }
        int nx = mx, ny = my; u8 cur = mbtn;
        if ((cur & 1) && !(prev_btn & 1)) {                  // left button just went down
            n = append(b, 0, "click at "); n = append_dec(b, n, nx); n = append(b, n, ", "); append_dec(b, n, ny);
            con_print(b); conred = true;
        }
        prev_btn = cur;
        bool moved = (nx != cur_x || ny != cur_y);
        if (redraw || conred || moved || first) {
            hide_cursor();
            if (redraw) {
                shown_secs = secs;
                fill_rect(40, 110, 700, 120, 0x181830);
                n = append(b, 0, "ticks: "); n = append_dec(b, n, ticks);
                n = append(b, n, "   seconds: "); append_dec(b, n, secs);
                draw_text(52, 120, b, 0xFFFFFF);
                n = append(b, 0, "keys pressed: "); append_dec(b, n, keys);
                draw_text(52, 150, b, 0xFFFFFF);
                draw_text(52, 180, "you typed: ", 0xFFFF80);
                draw_text(52 + 11 * 8, 180, typed, 0xFFFFFF);
            }
            if (conred || first) con_draw();
            show_cursor(nx, ny, cur & 1);
            first = false;
        }
        asm volatile("hlt");
    }
}
