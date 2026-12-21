// gfx_usb.cpp - xHCI USB driver: keyboard, mouse and flash drive. See gfx_usb.h.
// Everything runs in the kernel's single thread of control. The controller is polled (no interrupts): events are read
// either by the 100 Hz timer (keyboard and mouse reports) or inside a "synchronous" call that waits for an answer.
#include "gfx.h"
#include "gfx_usb.h"
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;

extern "C" void kbd_push_scancode(unsigned char sc);
extern void mouse_apply(int dx, int dy, bool left);     // kernel.cpp: dx right, dy UP (PS/2 convention)

// ---------------------------------------------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------------------------------------------
static inline void io_out32(u16 port, u32 v) { asm volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32  io_in32(u16 port) { u32 v; asm volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static u32 pci_rd(u32 b, u32 d, u32 f, u32 off) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); return io_in32(0xCFC); }
static void pci_wr(u32 b, u32 d, u32 f, u32 off, u32 v) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); io_out32(0xCFC, v); }
static inline u64 tsc() { u32 lo, hi; asm volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static inline void barrier() { asm volatile ("" : : : "memory"); }
#define TSC_MS 2000000ull                                   // 1 ms is at least this many cycles on any CPU XIE runs on (>= 2 GHz is typical; this is generous)

static inline u32 rd32(volatile u8* base, u32 off) { return *(volatile u32*)(base + off); }
static inline void wr32(volatile u8* base, u32 off, u32 v) { *(volatile u32*)(base + off) = v; }

static void zero(void* p, u32 n) { u8* a = (u8*)p; for (u32 i = 0; i < n; i++) a[i] = 0; }
static void copy(void* d, const void* s, u32 n) { u8* a = (u8*)d; const u8* b = (const u8*)s; for (u32 i = 0; i < n; i++) a[i] = b[i]; }

// memory the controller reads and writes (DMA): a pool in the kernel's BSS (identity mapped, below 4 GB, never freed)
alignas(4096) static u8 g_pool[0x28000];
static u32 g_pool_used = 0;
static void* pool_alloc(u32 size, u32 align) {
    u32 at = (g_pool_used + align - 1) & ~(align - 1);
    if (at + size > sizeof(g_pool)) return 0;
    g_pool_used = at + size;
    return g_pool + at;
}

struct Trb { u64 p; u32 s; u32 c; };
struct Ring { Trb* base; u32 n; u32 enq; u32 cycle; };
static bool ring_make(Ring& r, u32 n) {
    r.base = (Trb*)pool_alloc(n * sizeof(Trb), 1024); r.n = n; r.enq = 0; r.cycle = 1;
    return r.base != 0;
}
// puts one TRB on the ring (the cycle bit goes in last so the controller never sees a half-written TRB)
static void ring_push(Ring& r, u64 p, u32 s, u32 c) {
    Trb& t = r.base[r.enq];
    t.p = p; t.s = s; barrier();
    t.c = (c & ~1u) | r.cycle;
    barrier();
    r.enq++;
    if (r.enq == r.n - 1) {                                  // last slot holds the link back to the start
        Trb& l = r.base[r.n - 1];
        l.p = (u64)(__UINTPTR_TYPE__)r.base; l.s = 0; barrier();
        l.c = (6u << 10) | 2u | r.cycle;                     // LINK, toggle cycle
        barrier();
        r.enq = 0; r.cycle ^= 1;
    }
}
static u64 ring_ptr(Ring& r) { return (u64)(__UINTPTR_TYPE__)(r.base + r.enq) | r.cycle; }

// ---------------------------------------------------------------------------------------------------------------
// controller state
// ---------------------------------------------------------------------------------------------------------------
struct Dev {
    bool used; u8 slot, port, speed;
    Ring ep0; u8* out_ctx; u8* in_ctx;
    // HID
    bool kbd, mouse; u8 hid_dci; Ring hid_ring; u8* hid_buf; u8 prev[8]; u32 held_key; u64 held_since, last_rep;
    // mass storage
    bool msc; u8 bin_dci, bout_dci; Ring bin, bout; u8 iface;
};
static volatile u8* g_cap = 0; static volatile u8* g_op = 0; static volatile u8* g_rt = 0; static volatile u8* g_db = 0;
static u32 g_ctxsz = 32, g_maxslots = 0, g_maxports = 0;
static u64* g_dcbaa = 0; static Ring g_cmd; static Trb* g_evr = 0; static u32 g_ev_deq = 0, g_ev_cycle = 1;
static Dev g_dev[8];
static bool g_ok = false, g_kbd = false, g_mouse = false;
static int g_sync = 0;                                       // > 0 while main code waits for an answer (the timer must not touch the controller then)
static u16 g_vendor = 0, g_device = 0; static u32 g_bar = 0; static u32 g_nports_dev = 0;
static char g_note[160];

static volatile bool g_cmd_done; static u32 g_cmd_cc, g_cmd_slot;
static volatile bool g_x_done[8][32]; static u32 g_x_cc[8][32], g_x_len[8][32];

static void kbd_report(Dev& d, const u8* r);
static void mouse_report(Dev& d, const u8* r);
static void hid_requeue(Dev& d);

// reads every finished event and acts on it
static void process_events() {
    bool any = false;
    for (;;) {
        Trb& e = g_evr[g_ev_deq];
        if ((e.c & 1) != g_ev_cycle) break;
        u32 type = (e.c >> 10) & 63;
        if (type == 33) { g_cmd_cc = e.s >> 24; g_cmd_slot = e.c >> 24; g_cmd_done = true; }
        else if (type == 32) {
            u32 slot = e.c >> 24, dci = (e.c >> 16) & 31, cc = e.s >> 24;
            if (slot < 8 && dci < 32) {
                g_x_cc[slot][dci] = cc; g_x_len[slot][dci] = e.s & 0xFFFFFF; g_x_done[slot][dci] = true;
                Dev& d = g_dev[slot];
                if (d.used && (d.kbd || d.mouse) && dci == d.hid_dci) {
                    if (cc == 1 || cc == 13) { if (d.kbd) kbd_report(d, d.hid_buf); else mouse_report(d, d.hid_buf); }
                    g_x_done[slot][dci] = false;
                    hid_requeue(d);
                }
            }
        }
        any = true;
        g_ev_deq++; if (g_ev_deq == 256) { g_ev_deq = 0; g_ev_cycle ^= 1; }
    }
    if (any) {
        u64 p = (u64)(__UINTPTR_TYPE__)(g_evr + g_ev_deq) | 8;     // bit 3 clears "event handler busy"
        wr32(g_rt, 0x38, (u32)p); wr32(g_rt, 0x3C, (u32)(p >> 32));
    }
}

static bool wait_cmd() {
    u64 end = tsc() + 1000 * TSC_MS;
    while (!g_cmd_done) { process_events(); if (tsc() > end) return false; }
    return g_cmd_cc == 1;
}
// sends one command TRB and waits for the answer; returns the completion code (1 = success) or 0 on time-out
static u32 command(u64 p, u32 s, u32 c) {
    g_cmd_done = false; g_sync++;
    ring_push(g_cmd, p, s, c); barrier();
    wr32(g_db, 0, 0);
    bool ok = wait_cmd(); (void)ok; g_sync--;
    return g_cmd_done ? g_cmd_cc : 0;
}
static bool wait_xfer(Dev& d, u32 dci, u32 ms) {
    u64 end = tsc() + (u64)ms * TSC_MS;
    while (!g_x_done[d.slot][dci]) { process_events(); if (tsc() > end) return false; }
    g_x_done[d.slot][dci] = false;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// control transfers on endpoint 0
// ---------------------------------------------------------------------------------------------------------------
static u8* g_ctl_buf = 0;                                     // 512 bytes for descriptors
static bool control(Dev& d, u8 reqtype, u8 req, u16 val, u16 idx, u16 len, void* data) {
    g_sync++;
    bool in = (reqtype & 0x80) != 0;
    u64 setup = (u64)reqtype | ((u64)req << 8) | ((u64)val << 16) | ((u64)idx << 32) | ((u64)len << 48);
    u32 trt = len ? (in ? 3 : 2) : 0;
    g_x_done[d.slot][1] = false;
    ring_push(d.ep0, setup, 8, (2u << 10) | (1u << 6) | (trt << 16));
    if (len) {
        if (!in && data) copy(g_ctl_buf, data, len);
        ring_push(d.ep0, (u64)(__UINTPTR_TYPE__)g_ctl_buf, len, (3u << 10) | (in ? (1u << 16) : 0));
    }
    ring_push(d.ep0, 0, 0, (4u << 10) | (1u << 5) | ((len && in) ? 0 : (1u << 16)));   // status stage, IOC
    barrier(); wr32(g_db, 4 * d.slot, 1);
    bool ok = wait_xfer(d, 1, 500) && (g_x_cc[d.slot][1] == 1 || g_x_cc[d.slot][1] == 13);
    if (ok && in && data && len) copy(data, g_ctl_buf, len);
    g_sync--;
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// context helpers
// ---------------------------------------------------------------------------------------------------------------
static u32* ctx(u8* base, u32 index) { return (u32*)(base + g_ctxsz * index); }   // 0 = control, 1 = slot, 2 = ep0, 3 = DCI 2 ...
static void set_ep(u8* in_ctx, u32 dci, u32 type, u32 mps, u32 interval, Ring& r, u32 avg) {
    u32* e = ctx(in_ctx, 1 + dci);
    zero(e, 32);
    e[0] = interval << 16;
    e[1] = (3u << 1) | (type << 3) | (mps << 16);
    u64 p = (u64)(__UINTPTR_TYPE__)r.base | 1;
    e[2] = (u32)p; e[3] = (u32)(p >> 32);
    e[4] = avg | (avg << 16);
}

static u32 log2_floor(u32 v) { u32 n = 0; while (v > 1) { v >>= 1; n++; } return n; }

// ---------------------------------------------------------------------------------------------------------------
// HID
// ---------------------------------------------------------------------------------------------------------------
static const u8 hid2set1[0x65] = {
    0,0,0,0, 0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C,   // 00-1D
    0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,                                                                                          // 1E-27 1..0
    0x1C,0x01,0x0E,0x0F,0x39,0x0C,0x0D,0x1A,0x1B,0x2B,0x2B,0x27,0x28,0x29,0x33,0x34,0x35,0x3A,                                                   // 28-39
    0x3B,0x3C,0x3D,0x3E,0x3F,0x40,0x41,0x42,0x43,0x44,0x57,0x58,                                                                                // 3A-45 F1..F12
    0,0x46,0,                                                                                                                                  // 46 PrtSc, 47 ScrLk, 48 Pause
    0x52,0x47,0x49,0x53,0x4F,0x51,0x4D,0x4B,0x50,0x48,                                                                                         // 49-52 (extended)
    0x45,0x35,0x37,0x4A,0x4E,0x1C,0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52,0x53,0x56 };                                                // 53-64 keypad
static bool hid_ext(u32 u) { return (u >= 0x49 && u <= 0x52) || u == 0x54 || u == 0x58; }

static void push_key(u32 usage, bool make) {
    if (usage >= sizeof(hid2set1) || hid2set1[usage] == 0) return;
    u8 sc = hid2set1[usage];
    if (hid_ext(usage)) kbd_push_scancode(0xE0);
    kbd_push_scancode(make ? sc : (u8)(sc | 0x80));
}
static void push_mod(u32 bit, bool make) {
    static const u8 mods[8] = { 0x1D, 0x2A, 0x38, 0x5B, 0x1D, 0x36, 0x38, 0x5C };
    static const u8 ext[8]  = { 0,    0,    0,    1,    1,    0,    1,    1 };
    if (ext[bit]) kbd_push_scancode(0xE0);
    kbd_push_scancode(make ? mods[bit] : (u8)(mods[bit] | 0x80));
}
extern volatile unsigned int ticks;
static void kbd_report(Dev& d, const u8* r) {
    for (u32 b = 0; b < 8; b++) {
        bool was = (d.prev[0] >> b) & 1, now = (r[0] >> b) & 1;
        if (was != now) push_mod(b, now);
    }
    for (u32 i = 2; i < 8; i++) {                           // keys that went up
        u8 k = d.prev[i]; if (!k) continue;
        bool still = false; for (u32 j = 2; j < 8; j++) if (r[j] == k) still = true;
        if (!still) { push_key(k, false); if (d.held_key == k) d.held_key = 0; }
    }
    for (u32 i = 2; i < 8; i++) {                           // keys that went down
        u8 k = r[i]; if (!k || k == 1) continue;
        bool was = false; for (u32 j = 2; j < 8; j++) if (d.prev[j] == k) was = true;
        if (!was) { push_key(k, true); d.held_key = k; d.held_since = ticks; d.last_rep = ticks; }
    }
    for (u32 i = 0; i < 8; i++) d.prev[i] = r[i];
}
static void mouse_report(Dev& d, const u8* r) {
    (void)d;
    int dx = (signed char)r[1], dy = (signed char)r[2];
    mouse_apply(dx, -dy, (r[0] & 1) != 0);
}
static void hid_requeue(Dev& d) {
    ring_push(d.hid_ring, (u64)(__UINTPTR_TYPE__)d.hid_buf, 8, (1u << 10) | (1u << 5) | (1u << 2));   // normal TRB, IOC, ISP
    barrier(); wr32(g_db, 4 * d.slot, d.hid_dci);
}

// ---------------------------------------------------------------------------------------------------------------
// mass storage (bulk-only transport)
// ---------------------------------------------------------------------------------------------------------------
static Dev* g_msc = 0;
static u32 g_msc_blocks = 0, g_msc_blksz = 512, g_tag = 1;
static u8* g_msc_cmd = 0;                                   // 64 bytes: CBW / CSW
static u8* g_msc_cache = 0;                                 // 64 sectors
#define CACHE_SECT 64
static u32 g_cache_lba = 0xFFFFFFFF;

static bool bulk(Dev& d, bool in, void* buf, u32 len) {
    Ring& r = in ? d.bin : d.bout; u32 dci = in ? d.bin_dci : d.bout_dci;
    g_x_done[d.slot][dci] = false;
    ring_push(r, (u64)(__UINTPTR_TYPE__)buf, len, (1u << 10) | (1u << 5));
    barrier(); wr32(g_db, 4 * d.slot, dci);
    if (!wait_xfer(d, dci, 3000)) return false;
    u32 cc = g_x_cc[d.slot][dci];
    return cc == 1 || cc == 13;
}
// one SCSI command; dir_in = data comes from the stick
static bool msc_cmd(const u8* cdb, u32 cdblen, bool dir_in, void* data, u32 len) {
    Dev& d = *g_msc; g_sync++;
    u32* w = (u32*)g_msc_cmd; zero(g_msc_cmd, 64);
    w[0] = 0x43425355; w[1] = g_tag++; w[2] = len; g_msc_cmd[12] = dir_in ? 0x80 : 0; g_msc_cmd[13] = 0; g_msc_cmd[14] = (u8)cdblen;
    copy(g_msc_cmd + 15, cdb, cdblen);
    bool ok = bulk(d, false, g_msc_cmd, 31);
    if (ok && len) ok = bulk(d, dir_in, data, len);
    if (ok) {
        zero(g_msc_cmd + 32, 16);
        ok = bulk(d, true, g_msc_cmd + 32, 13);
        if (ok) { u32* c = (u32*)(g_msc_cmd + 32); ok = (c[0] == 0x53425355 && g_msc_cmd[32 + 12] == 0); }
    }
    g_sync--;
    return ok;
}
static bool msc_read_blocks(u32 lba, u32 n, void* buf) {
    u8 cdb[10] = { 0x28, 0, (u8)(lba >> 24), (u8)(lba >> 16), (u8)(lba >> 8), (u8)lba, 0, (u8)(n >> 8), (u8)n, 0 };
    return msc_cmd(cdb, 10, true, buf, n * 512);
}
bool usb_msc_present() { return g_msc != 0 && g_msc_blocks != 0; }
unsigned int usb_msc_sectors() { return g_msc_blocks; }
bool usb_msc_read(unsigned int lba, void* buf) {
    if (!usb_msc_present() || lba >= g_msc_blocks) return false;
    u32 base = lba & ~(CACHE_SECT - 1);
    if (g_cache_lba != base) {
        u32 n = CACHE_SECT; if (base + n > g_msc_blocks) n = g_msc_blocks - base;
        g_cache_lba = 0xFFFFFFFF;
        if (!msc_read_blocks(base, n, g_msc_cache)) {
            if (!msc_read_blocks(lba, 1, g_msc_cache)) return false;       // fall back to the one sector
            copy(buf, g_msc_cache, 512); return true;
        }
        g_cache_lba = base;
    }
    copy(buf, g_msc_cache + (lba - base) * 512, 512);
    return true;
}
bool usb_msc_write(unsigned int lba, const void* buf) {
    if (!usb_msc_present() || lba >= g_msc_blocks) return false;
    static u8 sec[512] __attribute__((aligned(64)));
    copy(sec, buf, 512);
    u8 cdb[10] = { 0x2A, 0, (u8)(lba >> 24), (u8)(lba >> 16), (u8)(lba >> 8), (u8)lba, 0, 0, 1, 0 };
    if (!msc_cmd(cdb, 10, false, sec, 512)) return false;
    u32 base = lba & ~(CACHE_SECT - 1);
    if (g_cache_lba == base) copy(g_msc_cache + (lba - base) * 512, buf, 512);
    return true;
}

// the XIE partitions on the stick (MBR): type 0xDA = system area, first FAT32 (0x0B/0x0C) = data
static u32 g_sys_start = 0, g_sys_size = 0, g_data_start = 0;
static void find_partitions() {
    static u8 mbr[512] __attribute__((aligned(64)));
    g_sys_start = g_sys_size = g_data_start = 0;
    if (!usb_msc_read(0, mbr) || mbr[510] != 0x55 || mbr[511] != 0xAA) return;
    for (int i = 0; i < 4; i++) {
        u8* p = mbr + 446 + 16 * i; u32 start = *(u32*)(p + 8), size = *(u32*)(p + 12);
        if (p[4] == 0xDA && !g_sys_start) { g_sys_start = start; g_sys_size = size; }
        if ((p[4] == 0x0B || p[4] == 0x0C) && !g_data_start) g_data_start = start;
    }
}
bool usb_sys_present() { return g_sys_start != 0; }
bool usb_sys_read(unsigned int lba, void* buf) { return g_sys_start && lba < g_sys_size && usb_msc_read(g_sys_start + lba, buf); }
bool usb_sys_write(unsigned int lba, const void* buf) { return g_sys_start && lba < g_sys_size && usb_msc_write(g_sys_start + lba, buf); }
unsigned int usb_data_start() { return g_data_start; }

// ---------------------------------------------------------------------------------------------------------------
// bringing a device up
// ---------------------------------------------------------------------------------------------------------------
static void note(const char* s) { u32 n = 0; while (g_note[n]) n++; u32 i = 0; while (s[i] && n + 1 < sizeof(g_note)) g_note[n++] = s[i++]; g_note[n] = 0; }

static bool setup_device(u32 port, u32 speed) {
    u32 r = command(0, 0, 9u << 10);                         // ENABLE SLOT
    if (r != 1) { note("enable-slot failed. "); return false; }
    u32 sid = g_cmd_slot; if (sid == 0 || sid >= 8) { note("slot id too big. "); return false; }
    Dev& v = g_dev[sid]; zero(&v, sizeof(v));
    v.used = true; v.slot = (u8)sid; v.port = (u8)port; v.speed = (u8)speed;
    v.out_ctx = (u8*)pool_alloc(g_ctxsz * 32, 64); v.in_ctx = (u8*)pool_alloc(g_ctxsz * 33, 64);
    if (!v.out_ctx || !v.in_ctx || !ring_make(v.ep0, 32)) { note("out of pool. "); return false; }
    g_dcbaa[v.slot] = (u64)(__UINTPTR_TYPE__)v.out_ctx;
    u32* ic = ctx(v.in_ctx, 0); ic[1] = 3;                   // add: slot + ep0
    u32* sc = ctx(v.in_ctx, 1); sc[0] = (speed << 20) | (1u << 27); sc[1] = (port + 1) << 16;
    u32 mps = speed == 4 ? 512 : speed == 3 ? 64 : 8;        // 4 = SuperSpeed, 3 = HighSpeed, FS/LS start at 8
    set_ep(v.in_ctx, 1, 4, mps, 0, v.ep0, 8);
    r = command((u64)(__UINTPTR_TYPE__)v.in_ctx, 0, (11u << 10) | ((u32)v.slot << 24));   // ADDRESS DEVICE
    if (r != 1) { note("address-device failed. "); return false; }
    // device descriptor, then configuration descriptor
    u8 desc[64];
    if (!control(v, 0x80, 6, 0x0100, 0, 18, desc)) { note("no device descriptor. "); return false; }
    u8 cfg[256]; zero(cfg, sizeof(cfg));
    if (!control(v, 0x80, 6, 0x0200, 0, 9, cfg)) { note("no config descriptor. "); return false; }
    u32 total = cfg[2] | (cfg[3] << 8); if (total > sizeof(cfg)) total = sizeof(cfg);
    if (!control(v, 0x80, 6, 0x0200, 0, (u16)total, cfg)) { note("no full config. "); return false; }
    // walk the descriptors: look for boot keyboard / boot mouse (class 3, subclass 1) and mass storage bulk-only (8/6/0x50)
    u32 want_dci_mask = 0, maxdci = 1; int iface = -1; int ikind = 0;     // ikind 1 kbd 2 mouse 3 msc
    u32 hid_ep = 0, hid_mps = 8, hid_int = 8, bin = 0, bout = 0, bmps = 512;
    for (u32 o = 9; o + 2 <= total && cfg[o] >= 2; o += cfg[o]) {
        if (cfg[o + 1] == 4) {                              // interface
            if (iface >= 0 && ikind) break;                 // already found one usable interface: use only that
            iface = cfg[o + 2]; ikind = 0; hid_ep = bin = bout = 0;
            if (cfg[o + 5] == 3 && cfg[o + 6] == 1 && cfg[o + 7] == 1) ikind = 1;
            else if (cfg[o + 5] == 3 && cfg[o + 6] == 1 && cfg[o + 7] == 2) ikind = 2;
            else if (cfg[o + 5] == 8 && cfg[o + 6] == 6 && cfg[o + 7] == 0x50) ikind = 3;
        } else if (cfg[o + 1] == 5 && ikind) {              // endpoint
            u32 addr = cfg[o + 2], attr = cfg[o + 3] & 3, em = cfg[o + 4] | (cfg[o + 5] << 8), iv = cfg[o + 6];
            if ((ikind == 1 || ikind == 2) && attr == 3 && (addr & 0x80)) { hid_ep = addr & 15; hid_mps = em & 0x7FF; hid_int = iv; }
            if (ikind == 3 && attr == 2) { if (addr & 0x80) bin = addr & 15; else bout = addr & 15; bmps = em & 0x7FF; }
        }
    }
    if (!ikind) { return true; }                            // some other kind of device: leave it alone
    v.iface = (u8)iface;
    u32* sc2 = ctx(v.in_ctx, 1); sc2[0] = (speed << 20); sc2[1] = (port + 1) << 16;
    if (ikind == 1 || ikind == 2) {
        if (!hid_ep) return true;
        v.hid_dci = (u8)(hid_ep * 2 + 1);
        u32 interval;
        if (speed == 1 || speed == 2) { u32 f = hid_int * 8; interval = log2_floor(f ? f : 8); }     // low/full speed: frames -> 125 us units
        else interval = hid_int ? hid_int - 1 : 3;
        if (interval > 10) interval = 10;
        if (!ring_make(v.hid_ring, 16)) return false;
        v.hid_buf = (u8*)pool_alloc(64, 64);
        set_ep(v.in_ctx, v.hid_dci, 7, hid_mps > 8 ? 8 : hid_mps, interval, v.hid_ring, 8);
        maxdci = v.hid_dci; want_dci_mask = 1u << v.hid_dci;
        v.kbd = ikind == 1; v.mouse = ikind == 2;
    } else {
        if (!bin || !bout) return true;
        v.bin_dci = (u8)(bin * 2 + 1); v.bout_dci = (u8)(bout * 2);
        if (!ring_make(v.bin, 16) || !ring_make(v.bout, 16)) return false;
        u32 m = speed == 4 ? 1024 : speed == 3 ? 512 : 64; (void)bmps;
        set_ep(v.in_ctx, v.bout_dci, 2, m, 0, v.bout, 512);
        set_ep(v.in_ctx, v.bin_dci, 6, m, 0, v.bin, 512);
        maxdci = v.bin_dci > v.bout_dci ? v.bin_dci : v.bout_dci;
        want_dci_mask = (1u << v.bin_dci) | (1u << v.bout_dci);
        v.msc = true;
    }
    ic = ctx(v.in_ctx, 0); ic[0] = 0; ic[1] = 1 | want_dci_mask;
    sc2[0] = (speed << 20) | (maxdci << 27);
    r = command((u64)(__UINTPTR_TYPE__)v.in_ctx, 0, (12u << 10) | ((u32)v.slot << 24));   // CONFIGURE ENDPOINT
    if (r != 1) { note("configure-endpoint failed. "); v.kbd = v.mouse = v.msc = false; return false; }
    if (!control(v, 0, 9, cfg[5], 0, 0, 0)) note("set-config failed. ");                  // SET_CONFIGURATION(value)
    if (v.kbd || v.mouse) {
        control(v, 0x21, 0x0B, 0, v.iface, 0, 0);            // SET_PROTOCOL: boot protocol
        control(v, 0x21, 0x0A, 0, v.iface, 0, 0);            // SET_IDLE: only report changes
        if (v.kbd) g_kbd = true; else g_mouse = true;
        hid_requeue(v);
    }
    if (v.msc && !g_msc) {
        g_msc = &v;
        // wait for the stick to get ready, then ask its size
        bool ready = false;
        for (int t = 0; t < 40 && !ready; t++) { u8 tur[6] = { 0, 0, 0, 0, 0, 0 }; ready = msc_cmd(tur, 6, false, 0, 0); if (!ready) { u64 e = tsc() + 50 * TSC_MS; while (tsc() < e) process_events(); } }
        u8 cap[8]; zero(cap, 8); u8 rc[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        static u8 capbuf[16] __attribute__((aligned(64)));
        if (ready && msc_cmd(rc, 10, true, capbuf, 8)) {
            u32 last = (capbuf[0] << 24) | (capbuf[1] << 16) | (capbuf[2] << 8) | capbuf[3];
            g_msc_blksz = (capbuf[4] << 24) | (capbuf[5] << 16) | (capbuf[6] << 8) | capbuf[7];
            g_msc_blocks = last + 1;
            if (g_msc_blksz != 512) { note("stick sectors are not 512 bytes. "); g_msc_blocks = 0; }
        } else { note("stick did not answer. "); }
        if (!g_msc_blocks) g_msc = 0; else find_partitions();
    }
    return true;
}

static void scan_ports() {
    for (u32 p = 0; p < g_maxports; p++) {
        u32 off = 0x400 + 0x10 * p;
        u32 sc = rd32(g_op, off);
        if (!(sc & 1)) continue;                             // nothing plugged in
        wr32(g_op, off, (sc & 0x0E01C3E0) | (1u << 4));      // reset the port
        u64 end = tsc() + 600 * TSC_MS; u32 s2 = 0;
        for (;;) { s2 = rd32(g_op, off); if (s2 & (1u << 21)) break; if (tsc() > end) break; }
        wr32(g_op, off, (rd32(g_op, off) & 0x0E01C3E0) | (1u << 21) | (1u << 17));   // clear the "reset done" and "connect change" flags
        s2 = rd32(g_op, off);
        if (!(s2 & 2)) continue;                             // not enabled after reset
        g_nports_dev++;
        u32 speed = (s2 >> 10) & 15;
        u64 settle = tsc() + 20 * TSC_MS; while (tsc() < settle) { }
        setup_device(p, speed);
    }
}

// ---------------------------------------------------------------------------------------------------------------
// start-up
// ---------------------------------------------------------------------------------------------------------------
bool usb_present() { return g_ok; }
bool usb_kbd_present() { return g_kbd; }
bool usb_mouse_present() { return g_mouse; }

#if defined(__x86_64__)
// Maps the 2 MB page that holds a high controller (physical address above 4 GB) at virtual 0xFFC00000 (the firmware flash
// area, which XIE never uses). The top-level 3 GB..4 GB table is shared by every table set, so one entry is enough.
static volatile u8* map_high(u64 phys) {
    u64 cr3; asm volatile ("mov %%cr3, %0" : "=r"(cr3));
    u64* pml4 = (u64*)(__UINTPTR_TYPE__)(cr3 & ~0xFFFULL);
    u64* pdpt = (u64*)(__UINTPTR_TYPE__)(pml4[0] & 0x000FFFFFFFFFF000ULL);
    u64* pd = (u64*)(__UINTPTR_TYPE__)(pdpt[3] & 0x000FFFFFFFFFF000ULL);
    pd[510] = (phys & ~0x1FFFFFULL) | 0x93ULL | (1ULL << 63);          // present, writable, uncached, 2 MB page, no-execute
    asm volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");           // flush the translation cache
    return (volatile u8*)(__UINTPTR_TYPE__)(0xFFC00000ULL + (phys & 0x1FFFFFULL));
}
#endif

bool usb_init() {
    g_note[0] = 0;
    for (u32 bus = 0; bus < 8 && !g_ok; bus++) for (u32 dev = 0; dev < 32 && !g_ok; dev++) for (u32 fn = 0; fn < 8 && !g_ok; fn++) {
        u32 id = pci_rd(bus, dev, fn, 0); if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
        u32 cls = pci_rd(bus, dev, fn, 8);
        if ((cls >> 8) != 0x0C0330) continue;                // serial bus, USB, xHCI
        u32 bar0 = pci_rd(bus, dev, fn, 0x10);
        if (bar0 & 1) continue;
        u32 bar_hi = (((bar0 >> 1) & 3) == 2) ? pci_rd(bus, dev, fn, 0x14) : 0;
        u32 base = bar0 & ~0xFu; if (!base && !bar_hi) continue;
        volatile u8* win = (volatile u8*)(__UINTPTR_TYPE__)base;
        if (bar_hi) {                                        // the firmware put the controller above 4 GB: give it a window below 4 GB
#if defined(__x86_64__)
            win = map_high(((u64)bar_hi << 32) | base);
#else
            note("xHCI BAR is above 4 GB (needs the 64-bit kernel). "); continue;
#endif
        }
        g_vendor = (u16)(id & 0xFFFF); g_device = (u16)(id >> 16); g_bar = (u32)(__UINTPTR_TYPE__)win;
        pci_wr(bus, dev, fn, 4, pci_rd(bus, dev, fn, 4) | 6);        // memory space + bus master
        if (g_vendor == 0x8086) { pci_wr(bus, dev, fn, 0xD8, pci_rd(bus, dev, fn, 0xDC)); pci_wr(bus, dev, fn, 0xD0, pci_rd(bus, dev, fn, 0xD4)); }   // Intel: hand the ports to xHCI
        g_cap = win;
        u32 caplen = rd32(g_cap, 0) & 0xFF;
        g_op = g_cap + caplen; g_rt = g_cap + rd32(g_cap, 0x18); g_db = g_cap + rd32(g_cap, 0x14);
        u32 hcs1 = rd32(g_cap, 4), hcs2 = rd32(g_cap, 8), hcc = rd32(g_cap, 0x10);
        g_maxslots = hcs1 & 0xFF; g_maxports = (hcs1 >> 24) & 0xFF; g_ctxsz = (hcc & 4) ? 64 : 32;
        if (g_maxslots > 7) g_maxslots = 7;
        // take the controller from the firmware (extended capability 1 = legacy support)
        u32 xecp = (hcc >> 16) & 0xFFFF;
        for (u32 guard = 0; xecp && guard < 32; guard++) {
            u32 cap = rd32(g_cap, xecp * 4);
            if ((cap & 0xFF) == 1) {
                wr32(g_cap, xecp * 4, cap | (1u << 24));
                u64 e = tsc() + 1000 * TSC_MS; while ((rd32(g_cap, xecp * 4) & (1u << 16)) && tsc() < e) { }
                wr32(g_cap, xecp * 4 + 4, 0);                // no more SMIs from the firmware
            }
            u32 nx = (cap >> 8) & 0xFF; if (!nx) break; xecp += nx;
        }
        // stop, reset
        wr32(g_op, 0, rd32(g_op, 0) & ~1u);
        u64 e = tsc() + 500 * TSC_MS; while (!(rd32(g_op, 4) & 1) && tsc() < e) { }
        wr32(g_op, 0, rd32(g_op, 0) | 2u);
        e = tsc() + 1000 * TSC_MS; while ((rd32(g_op, 0) & 2) && tsc() < e) { }
        e = tsc() + 1000 * TSC_MS; while ((rd32(g_op, 4) & (1u << 11)) && tsc() < e) { }
        if (rd32(g_op, 4) & (1u << 11)) { note("controller never became ready. "); continue; }
        zero(g_pool, sizeof(g_pool)); g_pool_used = 0;
        wr32(g_op, 0x38, g_maxslots);
        g_dcbaa = (u64*)pool_alloc(2048, 64);
        u32 nscratch = (((hcs2 >> 21) & 31) << 5) | ((hcs2 >> 27) & 31);
        if (nscratch) {
            u64* sp = (u64*)pool_alloc(nscratch * 8, 64);
            for (u32 i = 0; i < nscratch; i++) { void* pg = pool_alloc(4096, 4096); if (!pg || !sp) { note("scratchpad did not fit. "); break; } sp[i] = (u64)(__UINTPTR_TYPE__)pg; }
            g_dcbaa[0] = (u64)(__UINTPTR_TYPE__)sp;
        }
        u64 dp = (u64)(__UINTPTR_TYPE__)g_dcbaa; wr32(g_op, 0x30, (u32)dp); wr32(g_op, 0x34, (u32)(dp >> 32));
        if (!ring_make(g_cmd, 32)) continue;
        u64 cr = (u64)(__UINTPTR_TYPE__)g_cmd.base | 1; wr32(g_op, 0x18, (u32)cr); wr32(g_op, 0x1C, (u32)(cr >> 32));
        g_evr = (Trb*)pool_alloc(256 * sizeof(Trb), 4096);
        u64* erst = (u64*)pool_alloc(16, 64);
        erst[0] = (u64)(__UINTPTR_TYPE__)g_evr; erst[1] = 256;
        wr32(g_rt, 0x28, 1);
        u64 ev = (u64)(__UINTPTR_TYPE__)g_evr; wr32(g_rt, 0x38, (u32)ev); wr32(g_rt, 0x3C, (u32)(ev >> 32));
        u64 es = (u64)(__UINTPTR_TYPE__)erst; wr32(g_rt, 0x30, (u32)es); wr32(g_rt, 0x34, (u32)(es >> 32));
        g_ev_deq = 0; g_ev_cycle = 1;
        g_ctl_buf = (u8*)pool_alloc(512, 64); g_msc_cmd = (u8*)pool_alloc(64, 64); g_msc_cache = (u8*)pool_alloc(CACHE_SECT * 512, 32768);   // 32 KB aligned: one TRB may never cross a 64 KB boundary
        if (!g_dcbaa || !g_evr || !g_ctl_buf || !g_msc_cache) { note("pool too small. "); continue; }
        wr32(g_op, 0, rd32(g_op, 0) | 1u);                   // run
        e = tsc() + 500 * TSC_MS; while ((rd32(g_op, 4) & 1) && tsc() < e) { }
        if (rd32(g_op, 4) & 1) { note("controller did not start. "); continue; }
        g_ok = true;
        scan_ports();
    }
    return g_ok;
}

// Called by the 100 Hz timer: reads finished keyboard/mouse reports and repeats a held key.
void usb_tick() {
    if (!g_ok || g_sync) return;
    g_sync++;                                                // the timer must not re-enter while we are in here
    process_events();
    for (int i = 1; i < 8; i++) {
        Dev& d = g_dev[i];
        if (d.used && d.kbd && d.held_key) {
            u32 age = ticks - (u32)d.held_since;
            if (age > 50 && (ticks - (u32)d.last_rep) >= 3) { d.last_rep = ticks; push_key(d.held_key, true); }   // 500 ms, then about 33 per second
        }
    }
    g_sync--;
}

static void cat(char* out, int& n, int max, const char* s) { while (*s && n + 1 < max) out[n++] = *s++; out[n] = 0; }
static void cat_num(char* out, int& n, int max, u32 v, int base = 10) {
    char t[12]; int k = 0; if (!v) t[k++] = '0'; while (v) { t[k++] = "0123456789abcdef"[v % base]; v /= base; }
    while (k) { if (n + 1 < max) out[n++] = t[--k]; else --k; } out[n] = 0;
}
int usb_report(char* out, int max) {
    int n = 0; out[0] = 0;
    if (!g_ok) { cat(out, n, max, "USB: no xHCI controller started. "); cat(out, n, max, g_note); cat(out, n, max, "\n"); return n; }
    cat(out, n, max, "USB xHCI "); cat_num(out, n, max, g_vendor, 16); cat(out, n, max, ":"); cat_num(out, n, max, g_device, 16);
    cat(out, n, max, " ports "); cat_num(out, n, max, g_maxports); cat(out, n, max, ", devices up "); cat_num(out, n, max, g_nports_dev); cat(out, n, max, "\n");
    cat(out, n, max, g_kbd ? " keyboard: yes\n" : " keyboard: none\n");
    cat(out, n, max, g_mouse ? " mouse: yes\n" : " mouse: none\n");
    if (usb_msc_present()) { cat(out, n, max, " flash drive: "); cat_num(out, n, max, g_msc_blocks / 2048); cat(out, n, max, " MB, system partition "); cat(out, n, max, g_sys_start ? "yes" : "NO"); cat(out, n, max, ", data partition "); cat(out, n, max, g_data_start ? "yes\n" : "NO\n"); }
    else cat(out, n, max, " flash drive: none\n");
    if (g_note[0]) { cat(out, n, max, " notes: "); cat(out, n, max, g_note); cat(out, n, max, "\n"); }
    return n;
}
