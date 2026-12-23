// gfx_usb.cpp - xHCI USB driver: keyboard, mouse, flash drive and hubs. See gfx_usb.h.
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
static inline void io_out8(u16 port, u8 v) { asm volatile ("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline u8   io_in8(u16 port) { u8 v; asm volatile ("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void io_out32(u16 port, u32 v) { asm volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32  io_in32(u16 port) { u32 v; asm volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static u32 pci_rd(u32 b, u32 d, u32 f, u32 off) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); return io_in32(0xCFC); }
static void pci_wr(u32 b, u32 d, u32 f, u32 off, u32 v) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); io_out32(0xCFC, v); }
static inline u64 tsc() { u32 lo, hi; asm volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
static inline void barrier() { asm volatile ("" : : : "memory"); }
extern volatile unsigned int ticks;                         // kernel.cpp: goes up 100 times a second
void* kmalloc(unsigned int size);                           // kernel.cpp: memory from the kernel heap
static u32 g_ms = 5000000;                                  // CPU cycles in one millisecond (measured by measure_ms; 5 million = safe guess for a 5 GHz CPU)
#define TSC_MS ((u64)g_ms)
static u32 g_ms_cpuid = 0;                                          // what the CPU itself says (CPUID), cycles per ms; 0 = the CPU does not say
static u32 g_ms_ticks = 0;                                          // what the timer-tick method measured (shown in hwinfo so the two can be compared)
// Method 1: counts CPU cycles during 10 ms of the PC's timer chip (PIT channel 2), read by polling. It does not need interrupts, so it
// stays right on laptops where the tick count runs differently. Returns cycles per millisecond, or 0 when the chip does not answer.
static u32 pit_measure_once() {
    u8 old = io_in8(0x61);
    io_out8(0x61, (old & 0xFC) | 1);                                  // gate on, speaker off
    io_out8(0x43, 0xB0);                                              // channel 2, low+high byte, mode 0 (counts down once, then OUT goes high)
    io_out8(0x42, 0x9C); io_out8(0x42, 0x2E);                         // 0x2E9C = 11932 steps of 838 ns = 10 ms
    u64 a = tsc(), guard = a + 400000000ull;
    while (!(io_in8(0x61) & 0x20)) if (tsc() > guard) { io_out8(0x61, old); return 0; }
    u64 b = tsc();
    io_out8(0x61, old);
    return (u32)((b - a) / 10);
}
// Method 2 (the old one): counts CPU cycles in two kernel timer ticks (20 ms).
static u32 tick_measure() {
    u64 guard = tsc() + 400000000ull;
    u32 t = ticks; while (ticks == t) if (tsc() > guard) return 0;    // wait for the start of a tick (give up if the timer does not run)
    u64 a = tsc(); t = ticks; guard = a + 400000000ull;
    while (ticks - t < 2) if (tsc() > guard) return 0;
    return (u32)(tsc() - a) / 20;                                     // (fits in 32 bits up to a 200 GHz CPU)
}
// Method 3: ask the CPU. CPUID leaf 0x15 gives the crystal clock and the ratio to the TSC; leaf 0x16 gives the base speed in MHz.
// Returns cycles per millisecond, or 0 when the CPU does not say. (Real laptops: both timer methods above can be wrong, this one is the chip's own answer.)
static u32 cpuid_measure() {
    u32 a, b, c, d;
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0));
    u32 maxleaf = a;
    if (maxleaf >= 0x15) {
        asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x15));
        if (a != 0 && b != 0 && c != 0) {                             // TSC Hz = crystal Hz * numerator / denominator
            return (c / 1000) * b / a;                                // TSC kHz = crystal kHz * numerator / denominator (32-bit maths only: the 32-bit kernel cannot divide 64-bit numbers)
        }
    }
    if (maxleaf >= 0x16) {
        asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x16));
        if ((a & 0xFFFF) != 0) return (u32)(a & 0xFFFF) * 1000;       // base MHz * 1000 = cycles per ms (the TSC runs at the base speed)
    }
    return 0;
}
static void measure_ms() {
    g_ms_ticks = tick_measure();
    g_ms_cpuid = cpuid_measure();
    if (g_ms_cpuid >= 500000 && g_ms_cpuid <= 8000000) { g_ms = g_ms_cpuid; return; }   // the chip's own answer wins when believable
    u32 best = 0;                                                     // an interruption only makes a run look slower, so the biggest of 5 is the truth
    for (int i = 0; i < 5; i++) { u32 v = pit_measure_once(); if (v > best) best = v; }
    if (best >= 500000 && best <= 8000000) { g_ms = best; return; }   // 0.5 to 8 GHz: believable
    if (g_ms_ticks >= 100000) g_ms = g_ms_ticks;                      // chip did not answer: use the tick method
}
static void wait_ms(u32 ms) { u64 end = tsc() + (u64)ms * g_ms; while (tsc() < end) { } }

static inline u32 rd32(volatile u8* base, u32 off) { return *(volatile u32*)(base + off); }
static inline void wr32(volatile u8* base, u32 off, u32 v) { *(volatile u32*)(base + off) = v; }

static void zero(void* p, u32 n) { u8* a = (u8*)p; for (u32 i = 0; i < n; i++) a[i] = 0; }
static void copy(void* d, const void* s, u32 n) { u8* a = (u8*)d; const u8* b = (const u8*)s; for (u32 i = 0; i < n; i++) a[i] = b[i]; }

// memory the controller reads and writes (DMA): one block from the kernel heap (identity mapped, below 4 GB, never freed)
#define POOL_SIZE 0x60000
static u8* g_pool = 0;
static u32 g_pool_used = 0;
static void* pool_alloc(u32 size, u32 align) {
    u32 at = (g_pool_used + align - 1) & ~(align - 1);
    if (at + size > POOL_SIZE) return 0;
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
#define MAX_SLOT 32                                          // device slots 1..31 (a laptop's own webcam, Bluetooth ... use some too)
#define MAX_HID 3                                            // one wireless receiver can be a keyboard AND a mouse
struct Hid { u8 kind, dci, iface; u32 len; Ring ring; u8* buf; u8 prev[8]; u32 held_key; u32 held_since, last_rep; };   // kind: 1 keyboard, 2 mouse
struct Dev {
    bool used; u8 slot, port, speed;                         // port = the port on the PC itself (0 = first), also for devices behind hubs
    u8 depth, tt_slot, tt_port; u32 route;                   // depth 0 = plugged into the PC; route = the hub ports on the way, 4 bits each
    Ring ep0; u8* out_ctx; u8* in_ctx;
    Hid hid[MAX_HID]; u8 nhid;
    // mass storage
    bool msc; u8 bin_dci, bout_dci; Ring bin, bout;
    // USB Ethernet adapter (CDC-ECM): it reuses bin/bout for its two bulk endpoints
    bool ecm; u8 ecm_ctl_iface, ecm_data_iface, ecm_mac_str; u16 ecm_mps;
};
static volatile u8* g_cap = 0; static volatile u8* g_op = 0; static volatile u8* g_rt = 0; static volatile u8* g_db = 0;
static u32 g_ctxsz = 32, g_maxslots = 0, g_maxports = 0;
static u64* g_dcbaa = 0; static Ring g_cmd; static Trb* g_evr = 0; static u32 g_ev_deq = 0, g_ev_cycle = 1;
static Dev g_dev[MAX_SLOT];
static bool g_ok = false, g_kbd = false, g_mouse = false;
static int g_sync = 0;                                       // > 0 while main code waits for an answer (the timer must not touch the controller then)
static u16 g_vendor = 0, g_device = 0; static u32 g_bar = 0; static u32 g_nports_dev = 0, g_nhubs = 0, g_nctrl = 0;
static char g_note[160];

static volatile bool g_cmd_done; static u32 g_cmd_cc, g_cmd_slot;
static volatile bool g_x_done[MAX_SLOT][32]; static u8 g_x_cc[MAX_SLOT][32];

// ---- USB Ethernet adapter (CDC-ECM): the controller fills 8 receive buffers; the network code takes the frames out in order ----
#define ECM_RXN 8
#define ECM_BUF 2048                                         // one received Ethernet frame (at most 1514 bytes) per buffer
static u8* g_ecm_rx = 0;                                     // ECM_RXN buffers of ECM_BUF bytes
static u8* g_ecm_tx = 0;                                     // one buffer for sending
static volatile u32 g_ecm_len[ECM_RXN];                      // bytes received into each buffer (0 = a failed transfer)
static volatile u32 g_ecm_head = 0, g_ecm_tail = 0;          // head: next frame for the network code; tail: next buffer the controller finishes
static u32 g_ecm_rx_n = 0, g_ecm_tx_n = 0, g_ecm_err = 0;    // counters shown by hwinfo
static u8 g_ecm_mac[6];
// A receive transfer finished (called for every event on the adapter's bulk-in endpoint). s = the event's status word: completion code + bytes NOT transferred.
static void ecm_rx_event(u32 s) {
    u32 cc = s >> 24, left = s & 0xFFFFFF;
    u32 i = g_ecm_tail % ECM_RXN;
    bool ok = (cc == 1 || cc == 13) && left <= ECM_BUF;      // 1 = success, 13 = short packet (normal: frames are shorter than the buffer)
    g_ecm_len[i] = ok ? ECM_BUF - left : 0;
    if (!ok) g_ecm_err++;
    g_ecm_tail++;
}
static void kbd_report(Hid& d, const u8* r);
static void mouse_report(const u8* r);
static void hid_requeue(Dev& d, Hid& h);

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
            if (slot < MAX_SLOT && dci < 32) {
                g_x_cc[slot][dci] = (u8)cc; g_x_done[slot][dci] = true;
                Dev& d = g_dev[slot];
                if (d.used && d.ecm && dci == d.bin_dci) { g_x_done[slot][dci] = false; ecm_rx_event(e.s); }
                for (u32 k = 0; d.used && k < d.nhid; k++) {
                    Hid& h = d.hid[k]; if (h.dci != dci) continue;
                    g_x_done[slot][dci] = false;
                    if (cc != 1 && cc != 13) break;          // unplugged or stalled: do not ask this one again
                    if (h.kind == 1) kbd_report(h, h.buf); else mouse_report(h.buf);
                    hid_requeue(d, h);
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
    0x37,0x46,0,                                                                                                                                // 46 PrtSc, 47 ScrLk, 48 Pause
    0x52,0x47,0x49,0x53,0x4F,0x51,0x4D,0x4B,0x50,0x48,                                                                                         // 49-52 (extended)
    0x45,0x35,0x37,0x4A,0x4E,0x1C,0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52,0x53,0x56 };                                                // 53-64 keypad
static bool hid_ext(u32 u) { return (u >= 0x49 && u <= 0x52) || u == 0x54 || u == 0x58 || u == 0x46; }   // 0x46 = Print Screen (E0 37)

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
static void kbd_report(Hid& d, const u8* r) {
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
static void mouse_report(const u8* r) {
    int dx = (signed char)r[1], dy = (signed char)r[2];
    mouse_apply(dx, -dy, (r[0] & 1) != 0);
}
static void hid_requeue(Dev& d, Hid& h) {
    ring_push(h.ring, (u64)(__UINTPTR_TYPE__)h.buf, h.len, (1u << 10) | (1u << 5) | (1u << 2));   // normal TRB, IOC, ISP
    barrier(); wr32(g_db, 4 * d.slot, h.dci);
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
        if ((p[4] == 0x0B || p[4] == 0x0C || p[4] == 0xDB) && !g_data_start) g_data_start = start;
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

static void scan_hub(Dev& h, bool superspeed);

// Where a new device sits: which port of the PC, its speed, and (behind a hub) the hub it hangs on and the port of that hub.
struct Place { u32 port, speed; Dev* hub; u32 hub_port; };

// ---- USB Ethernet adapter: start-up and the two calls the network code uses ----
static void ecm_queue_rx(Dev& d, u32 i) {
    ring_push(d.bin, (u64)(__UINTPTR_TYPE__)(g_ecm_rx + i * ECM_BUF), ECM_BUF, (1u << 10) | (1u << 5));   // a normal transfer, interrupt when done
    barrier(); wr32(g_db, 4 * d.slot, d.bin_dci);
}
static Dev* g_ecm = 0;
static u32 g_ecm_gen = 0;                                    // counts every time the adapter appears or goes away (the network code watches it)
static void ecm_start(Dev& v) {
    u8 sb[64]; zero(sb, sizeof(sb));
    // the MAC address is stored as text: a string descriptor with 12 hex digits (each one a 16-bit character)
    if (!control(v, 0x80, 6, (u16)(0x0300 | v.ecm_mac_str), 0x0409, 26, sb) || sb[1] != 3 || sb[0] < 26) { note("ethernet: no MAC address. "); v.ecm = false; return; }
    for (int i = 0; i < 6; i++) {
        u8 hi = sb[2 + 4 * i], lo = sb[4 + 4 * i];
        hi = (u8)(hi <= '9' ? hi - '0' : (hi | 32) - 'a' + 10); lo = (u8)(lo <= '9' ? lo - '0' : (lo | 32) - 'a' + 10);
        if (hi > 15 || lo > 15) { note("ethernet: bad MAC address. "); v.ecm = false; return; }
        g_ecm_mac[i] = (u8)((hi << 4) | lo);
    }
    if (!g_ecm_rx) { g_ecm_rx = (u8*)pool_alloc(ECM_RXN * ECM_BUF, 64); g_ecm_tx = (u8*)pool_alloc(ECM_BUF, 64); }   // (once: plugging the adapter in again reuses the same buffers)
    if (!g_ecm_rx || !g_ecm_tx) { note("out of pool (ethernet). "); g_ecm_rx = 0; v.ecm = false; return; }
    control(v, 0x01, 11, 1, v.ecm_data_iface, 0, 0);          // SET_INTERFACE: alternative 1 = the one with the data endpoints
    control(v, 0x21, 0x43, 0x000C, v.ecm_ctl_iface, 0, 0);    // SET_ETHERNET_PACKET_FILTER: our own address + broadcast only (no multicast, not promiscuous)
    g_ecm = &v; g_ecm_head = g_ecm_tail = 0; g_ecm_gen++;
    for (u32 i = 0; i < ECM_RXN; i++) ecm_queue_rx(v, i);
}
bool usb_net_present() { return g_ecm != 0; }
unsigned int usb_net_generation() { return g_ecm_gen; }
const unsigned char* usb_net_mac() { return g_ecm_mac; }
// Sends one Ethernet frame (14..1514 bytes, no CRC). Waits until the adapter took it.
bool usb_net_send(const unsigned char* f, int len) {
    if (!g_ecm || len < 14 || len > 1514) return false;
    Dev& d = *g_ecm; u32 n = (u32)len;
    copy(g_ecm_tx, f, n);
    if (n % d.ecm_mps == 0) g_ecm_tx[n++] = 0;                // a frame that exactly fills USB packets would need an empty packet after it; one padding byte (ignored by IP) does the same job
    g_sync++;
    bool ok = bulk(d, false, g_ecm_tx, n);
    g_sync--;
    if (ok) g_ecm_tx_n++; else g_ecm_err++;
    return ok;
}
// Copies the oldest received frame into out (room max). Returns its length, 0 = nothing waiting.
int usb_net_recv(unsigned char* out, int max) {
    if (!g_ecm) return 0;
    int got = 0;
    while (g_ecm_head != g_ecm_tail) {
        u32 i = g_ecm_head % ECM_RXN; u32 n = g_ecm_len[i];
        if (n >= 14 && (int)n <= max) { copy(out, g_ecm_rx + i * ECM_BUF, n); got = (int)n; g_ecm_rx_n++; }
        g_ecm_head++;
        ecm_queue_rx(*g_ecm, i);                               // hand the buffer back to the controller
        if (got) break;
    }
    return got;
}
// Does this configuration descriptor contain an interface of class c (3 = keyboard/mouse, 8 = storage, 9 = hub)?
static bool cfg_has(const u8* cfg, u32 total, u32 c) {
    for (u32 o = 9; o + 2 <= total && cfg[o] >= 2 && o + cfg[o] <= total; o += cfg[o]) if (cfg[o + 1] == 4 && cfg[o] >= 9 && cfg[o + 5] == c) return true;
    return false;
}
// Does it contain a CDC-ECM adapter? (control interface class 2 / subclass 6, a data interface class 10, and the "Ethernet" functional descriptor)
static bool cfg_has_ecm(const u8* cfg, u32 total) {
    bool ctl = false, data = false, func = false;
    for (u32 o = 9; o + 2 <= total && cfg[o] >= 2 && o + cfg[o] <= total; o += cfg[o]) {
        if (cfg[o + 1] == 4 && cfg[o] >= 9) { if (cfg[o + 5] == 2 && cfg[o + 6] == 6) ctl = true; else if (cfg[o + 5] == 0x0A) data = true; }
        else if (cfg[o + 1] == 0x24 && cfg[o] >= 13 && cfg[o + 2] == 0x0F) func = true;
    }
    return ctl && data && func;
}
static bool setup_device(const Place& at) {
    u32 port = at.port, speed = at.speed;
    u32 r = command(0, 0, 9u << 10);                         // ENABLE SLOT
    if (r != 1) { note("enable-slot failed. "); return false; }
    u32 sid = g_cmd_slot; if (sid == 0 || sid >= MAX_SLOT) { note("slot id too big. "); return false; }
    Dev& v = g_dev[sid]; zero(&v, sizeof(v));
    v.used = true; v.slot = (u8)sid; v.port = (u8)port; v.speed = (u8)speed;
    if (at.hub) {
        Dev& h = *at.hub;
        v.depth = (u8)(h.depth + 1);
        v.route = h.route | ((at.hub_port > 15 ? 15 : at.hub_port) << (4 * h.depth));
        if (speed == 1 || speed == 2) {                      // a slow device behind a high-speed hub: that hub translates for it
            if (h.speed == 3) { v.tt_slot = h.slot; v.tt_port = (u8)at.hub_port; }
            else { v.tt_slot = h.tt_slot; v.tt_port = h.tt_port; }
        }
    }
    v.out_ctx = (u8*)pool_alloc(g_ctxsz * 32, 64); v.in_ctx = (u8*)pool_alloc(g_ctxsz * 33, 64);
    if (!v.out_ctx || !v.in_ctx || !ring_make(v.ep0, 32)) { note("out of pool. "); v.used = false; return false; }
    g_dcbaa[v.slot] = (u64)(__UINTPTR_TYPE__)v.out_ctx;
    u32* ic = ctx(v.in_ctx, 0); ic[1] = 3;                   // add: slot + ep0
    u32* sc = ctx(v.in_ctx, 1);
    sc[0] = v.route | (speed << 20) | (1u << 27); sc[1] = (port + 1) << 16; sc[2] = v.tt_slot | ((u32)v.tt_port << 8);
    u32 mps = speed >= 4 ? 512 : speed == 3 ? 64 : 8;        // 4 and up = SuperSpeed, 3 = HighSpeed, FS/LS start at 8
    set_ep(v.in_ctx, 1, 4, mps, 0, v.ep0, 8);
    r = command((u64)(__UINTPTR_TYPE__)v.in_ctx, 0, (11u << 10) | ((u32)v.slot << 24));   // ADDRESS DEVICE
    if (r != 1) { note("address-device failed. "); v.used = false; command(0, 0, (10u << 10) | (sid << 24)); return false; }   // (give the slot back)
    wait_ms(5);
    // The first 8 bytes of the device descriptor say how big the device's control packets are. Full-speed devices may use 8, 16, 32 or 64:
    // the controller must know the right number before anything longer is read.
    u8 desc[18]; zero(desc, sizeof(desc));
    if (!control(v, 0x80, 6, 0x0100, 0, 8, desc)) { note("no device descriptor. "); return false; }
    if (speed == 1 && desc[7] != 8 && (desc[7] == 16 || desc[7] == 32 || desc[7] == 64)) {
        ctx(v.in_ctx, 0)[0] = 0; ctx(v.in_ctx, 0)[1] = 2;    // change ep0 only
        u32* e0 = ctx(v.in_ctx, 2); e0[1] = (e0[1] & 0xFFFF) | ((u32)desc[7] << 16);
        if (command((u64)(__UINTPTR_TYPE__)v.in_ctx, 0, (13u << 10) | ((u32)v.slot << 24)) != 1) note("evaluate-context failed. ");   // EVALUATE CONTEXT
    }
    if (!control(v, 0x80, 6, 0x0100, 0, 18, desc)) { note("no full device descriptor. "); return false; }
    static u8 cfg[512];                                      // (static: hubs inside hubs would need a lot of stack; nobody reads it after scan_hub starts)
    zero(cfg, sizeof(cfg));
    if (!control(v, 0x80, 6, 0x0200, 0, 9, cfg)) { note("no config descriptor. "); return false; }
    u32 total = cfg[2] | (cfg[3] << 8); if (total > sizeof(cfg)) total = sizeof(cfg);
    if (!control(v, 0x80, 6, 0x0200, 0, (u16)total, cfg)) { note("no full config. "); return false; }
    // Some adapters have several configurations (the first may be a vendor mode; another one is standard USB Ethernet = CDC-ECM).
    // When the first one has no keyboard/mouse/storage/hub and no ECM, look at the others and take the first one that has ECM.
    if (desc[17] > 1 && desc[4] != 9 && !cfg_has(cfg, total, 3) && !cfg_has(cfg, total, 8) && !cfg_has(cfg, total, 9) && !cfg_has_ecm(cfg, total)) {
        for (u32 ci = 1; ci < desc[17] && ci < 6; ci++) {
            if (!control(v, 0x80, 6, (u16)(0x0200 | ci), 0, 9, cfg)) continue;
            u32 t2 = cfg[2] | (cfg[3] << 8); if (t2 > sizeof(cfg)) t2 = sizeof(cfg);
            if (!control(v, 0x80, 6, (u16)(0x0200 | ci), 0, (u16)t2, cfg)) continue;
            if (cfg_has_ecm(cfg, t2)) { total = t2; break; }
            if (ci + 1 >= desc[17] || ci + 1 >= 6) { total = 0; }                    // none had ECM: read the first one again below
        }
        if (total == 0 || !cfg_has_ecm(cfg, total)) {
            zero(cfg, sizeof(cfg));
            control(v, 0x80, 6, 0x0200, 0, 9, cfg); total = cfg[2] | (cfg[3] << 8); if (total > sizeof(cfg)) total = sizeof(cfg);
            control(v, 0x80, 6, 0x0200, 0, (u16)total, cfg);
        }
    }
    // Walk the descriptors and pick everything we can use: boot keyboards and mice (class 3, subclass 1) and bulk-only storage (8/6/0x50).
    u32 mask = 0, maxdci = 1, bin = 0, bout = 0; int iface = 0, ikind = 0;   // ikind: 1 keyboard, 2 mouse, 3 storage, 4 hub, 6 USB Ethernet data interface
    int ecm_ctl = -1, ecm_data = -1, ecm_mac_idx = 0;
    bool hub = desc[4] == 9;
    for (u32 o = 9; o + 2 <= total && cfg[o] >= 2 && o + cfg[o] <= total; o += cfg[o]) {
        if (cfg[o + 1] == 4 && cfg[o] >= 9) {               // interface
            iface = cfg[o + 2]; ikind = 0;
            if (cfg[o + 3] != 0) { if (cfg[o + 3] == 1 && cfg[o + 5] == 0x0A && iface == ecm_data) ikind = 6; continue; }   // an alternative version of the interface: only alternative 1 of the Ethernet data interface is used (it has the two bulk endpoints)
            u32 c = cfg[o + 5], sub = cfg[o + 6], pr = cfg[o + 7];
            if (c == 3 && sub == 1 && (pr == 1 || pr == 2)) ikind = (int)pr;
            else if (c == 8 && sub == 6 && pr == 0x50 && !bin && !bout) ikind = 3;
            else if (c == 9) hub = true;
            else if (c == 2 && sub == 6 && ecm_ctl < 0) ecm_ctl = iface;
            else if (c == 0x0A && ecm_ctl >= 0 && ecm_data < 0) ecm_data = iface;
        } else if (cfg[o + 1] == 0x24 && cfg[o] >= 13 && cfg[o + 2] == 0x0F && ecm_ctl >= 0) {   // CDC "Ethernet networking" functional descriptor: byte 3 = which string holds the MAC address
            ecm_mac_idx = cfg[o + 3];
        } else if (cfg[o + 1] == 5 && cfg[o] >= 7 && ikind) {   // endpoint
            u32 addr = cfg[o + 2], num = addr & 15, attr = cfg[o + 3] & 3, em = (cfg[o + 4] | (cfg[o + 5] << 8)) & 0x7FF, iv = cfg[o + 6];
            if (!num) continue;
            if ((ikind == 1 || ikind == 2) && attr == 3 && (addr & 0x80) && v.nhid < MAX_HID) {
                Hid& h = v.hid[v.nhid];
                h.kind = (u8)ikind; h.iface = (u8)iface; h.dci = (u8)(num * 2 + 1);
                h.len = em < 8 ? 8 : em > 64 ? 64 : em;
                h.buf = (u8*)pool_alloc(64, 64);
                if (!h.buf || !ring_make(h.ring, 16)) { note("out of pool. "); return false; }
                u32 interval;
                if (speed == 1 || speed == 2) { u32 f = iv * 8; interval = log2_floor(f ? f : 8); }   // low/full speed: frames -> 125 us units
                else interval = iv ? iv - 1 : 3;
                if (interval > 10) interval = 10;
                set_ep(v.in_ctx, h.dci, 7, em ? em : 8, interval, h.ring, h.len);
                mask |= 1u << h.dci; if (h.dci > maxdci) maxdci = h.dci;
                v.nhid++; ikind = 0;                         // one endpoint per keyboard / mouse is enough
            } else if ((ikind == 3 || ikind == 6) && attr == 2) { if (addr & 0x80) bin = num; else bout = num; }
        }
    }
    if (bin && bout && ecm_data >= 0 && ecm_mac_idx && !g_ecm) { v.ecm = true; v.ecm_ctl_iface = (u8)ecm_ctl; v.ecm_data_iface = (u8)ecm_data; v.ecm_mac_str = (u8)ecm_mac_idx; }   // a USB Ethernet adapter (only the first one is used)
    if (bin && bout) {
        v.bin_dci = (u8)(bin * 2 + 1); v.bout_dci = (u8)(bout * 2);
        if (!ring_make(v.bin, 16) || !ring_make(v.bout, 16)) { note("out of pool. "); return false; }
        u32 m = speed >= 4 ? 1024 : speed == 3 ? 512 : 64;
        set_ep(v.in_ctx, v.bout_dci, 2, m, 0, v.bout, 512);
        set_ep(v.in_ctx, v.bin_dci, 6, m, 0, v.bin, 512);
        mask |= (1u << v.bin_dci) | (1u << v.bout_dci);
        if (v.bin_dci > maxdci) maxdci = v.bin_dci;
        if (v.bout_dci > maxdci) maxdci = v.bout_dci;
        if (v.ecm) v.ecm_mps = (u16)m; else v.msc = true;
    }
    if (hub) {
        v.nhid = 0; v.msc = false; v.ecm = false;
        if (!control(v, 0, 9, cfg[5], 0, 0, 0)) { note("hub set-config failed. "); return false; }
        scan_hub(v, speed >= 4);
        return true;
    }
    if (!mask) return true;                                  // some other kind of device: leave it alone
    ic = ctx(v.in_ctx, 0); ic[0] = 0; ic[1] = 1 | mask;
    sc = ctx(v.in_ctx, 1);
    sc[0] = v.route | (speed << 20) | (maxdci << 27); sc[1] = (port + 1) << 16; sc[2] = v.tt_slot | ((u32)v.tt_port << 8); sc[3] = 0;
    r = command((u64)(__UINTPTR_TYPE__)v.in_ctx, 0, (12u << 10) | ((u32)v.slot << 24));   // CONFIGURE ENDPOINT
    if (r != 1) { note("configure-endpoint failed. "); v.nhid = 0; v.msc = false; v.ecm = false; return false; }
    if (!control(v, 0, 9, cfg[5], 0, 0, 0)) note("set-config failed. ");                  // SET_CONFIGURATION(value)
    if (v.ecm) ecm_start(v);
    for (u32 k = 0; k < v.nhid; k++) {
        Hid& h = v.hid[k];
        control(v, 0x21, 0x0B, 0, h.iface, 0, 0);            // SET_PROTOCOL: boot protocol
        control(v, 0x21, 0x0A, 0, h.iface, 0, 0);            // SET_IDLE: only report changes
        if (h.kind == 1) g_kbd = true; else g_mouse = true;
        hid_requeue(v, h);
    }
    if (v.msc && !g_msc) {
        g_msc = &v;
        // wait for the stick to get ready, then ask its size
        bool ready = false;
        for (int t = 0; t < 40 && !ready; t++) { u8 tur[6] = { 0, 0, 0, 0, 0, 0 }; ready = msc_cmd(tur, 6, false, 0, 0); if (!ready) wait_ms(50); }
        u8 rc[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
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

// ---------------------------------------------------------------------------------------------------------------
// hubs
// ---------------------------------------------------------------------------------------------------------------
// The hub is a device like any other; its ports are driven with small control messages. We ask each port once at start-up.
static bool hub_port_status(Dev& h, u32 p, u32* st) {
    u8 b[4] = { 0, 0, 0, 0 };
    if (!control(h, 0xA3, 0, 0, (u16)p, 4, b)) return false;
    *st = b[0] | (b[1] << 8) | (b[2] << 16) | ((u32)b[3] << 24);       // low half: status now; high half: what changed
    return true;
}
static void hub_set(Dev& h, u32 p, u32 feature) { control(h, 0x23, 3, (u16)feature, (u16)p, 0, 0); }
static void hub_clear(Dev& h, u32 p, u32 feature) { control(h, 0x23, 1, (u16)feature, (u16)p, 0, 0); }

static void scan_hub(Dev& h, bool superspeed) {
    g_nhubs++;
    if (h.depth >= 5) { note("too many hubs in a row. "); return; }    // USB allows five
    u8 d[12]; zero(d, sizeof(d));
    if (!control(h, 0xA0, 6, superspeed ? 0x2A00 : 0x2900, 0, superspeed ? 12 : 8, d)) { note("no hub descriptor. "); return; }
    u32 ports = d[2], think = (d[3] >> 5) & 3, power_ms = d[5] * 2u;
    if (ports > 15) ports = 15;
    // tell the controller that this slot is a hub (it needs that to reach the devices behind it)
    u32* ic = ctx(h.in_ctx, 0); ic[0] = 0; ic[1] = 1;
    u32* sc = ctx(h.in_ctx, 1); const u32* now = ctx(h.out_ctx, 1);
    for (int i = 0; i < 4; i++) sc[i] = now[i];
    sc[0] = (sc[0] & 0x01FFFFFF) | (1u << 26) | (1u << 27);            // bit 26 = hub; one endpoint context in use
    sc[1] = (sc[1] & 0x00FFFFFF) | (ports << 24);
    sc[2] = (sc[2] & 0x0000FFFF) | (h.speed == 3 ? think << 16 : 0);
    sc[3] = 0;
    if (command((u64)(__UINTPTR_TYPE__)h.in_ctx, 0, (12u << 10) | ((u32)h.slot << 24)) != 1) { note("hub configure failed. "); return; }
    if (superspeed) control(h, 0x20, 12, h.depth, 0, 0, 0);            // SET_HUB_DEPTH
    for (u32 p = 1; p <= ports; p++) hub_set(h, p, 8);                 // PORT_POWER
    wait_ms(power_ms + 100);                                           // power has to settle, then the devices need 100 ms to show up
    for (u32 p = 1; p <= ports; p++) {
        u32 st = 0;
        if (!hub_port_status(h, p, &st) || !(st & 1)) continue;        // nothing plugged in here
        hub_set(h, p, 4);                                              // PORT_RESET
        for (int t = 0; t < 50; t++) { wait_ms(10); if (!hub_port_status(h, p, &st)) break; if (st & (1u << 20)) break; }
        hub_clear(h, p, 20); hub_clear(h, p, 16);                      // clear "reset done" and "connect changed"
        if ((st & 3) != 3) { note("hub port did not come up. "); continue; }
        wait_ms(20);
        g_nports_dev++;
        Place at; at.port = h.port; at.hub = &h; at.hub_port = p;
        at.speed = superspeed ? h.speed : (st & (1u << 9)) ? 2 : (st & (1u << 10)) ? 3 : 1;   // low, high, full
        setup_device(at);
    }
}

static bool bring_up_port(u32 p) {                           // resets one port of the PC and sets up what is plugged in; false = it did not work
    u32 off = 0x400 + 0x10 * p;
    wr32(g_op, off, (rd32(g_op, off) & 0x0E01C3E0) | (1u << 4));      // reset the port
    u64 end = tsc() + 600 * TSC_MS;
    while (!(rd32(g_op, off) & (1u << 21)) && tsc() < end) { }
    wr32(g_op, off, (rd32(g_op, off) & 0x0E01C3E0) | (1u << 21) | (1u << 17));   // clear the "reset done" and "connect change" flags
    u32 s2 = rd32(g_op, off);
    if (!(s2 & 2)) return false;                             // not enabled after reset
    wait_ms(20);
    Place at; at.port = p; at.speed = (s2 >> 10) & 15; at.hub = 0; at.hub_port = 0;
    return setup_device(at);
}
static void scan_ports() {
    bool done[256]; for (int i = 0; i < 256; i++) done[i] = false;
    for (u32 p = 0; p < g_maxports; p++) {                   // some controllers keep the port power off after a reset
        u32 off = 0x400 + 0x10 * p, sc = rd32(g_op, off);
        if (!(sc & (1u << 9))) wr32(g_op, off, (sc & 0x0E01C3E0) | (1u << 9));
    }
    wait_ms(200);                                            // real devices need a moment before the port sees them
    for (int pass = 0; pass < 2; pass++) {
        for (u32 p = 0; p < g_maxports; p++) {
            if (done[p] || !(rd32(g_op, 0x400 + 0x10 * p) & 1)) continue;        // nothing plugged in
            done[p] = true; g_nports_dev++;
            if (!bring_up_port(p) && !bring_up_port(p)) note("a port failed twice. ");
        }
        if (g_kbd || g_mouse || g_msc) break;
        wait_ms(500);                                        // nothing useful yet: give slow devices one more chance
    }
}

// ---------------------------------------------------------------------------------------------------------------
// hot-plug (PC ports only; devices behind a hub are still only found at start-up)
// Called about once a second from the network code (main program, never from the timer): sets up what was plugged in and forgets what was unplugged.
// ---------------------------------------------------------------------------------------------------------------
static u8 g_port_tries[256];                                 // how often we tried to set up the thing on this port (reset when it is unplugged)
static void remove_port_devices(u32 p) {
    for (int i = 1; i < MAX_SLOT; i++) {
        Dev& d = g_dev[i];
        if (!d.used || d.port != p) continue;
        if (d.msc) continue;                                 // never forget the flash drive XIE may be running from
        bool was_ecm = (g_ecm == &d);
        d.used = false; d.ecm = false; d.nhid = 0;
        if (was_ecm) { g_ecm = 0; g_ecm_gen++; }
        g_dcbaa[i] = 0;
        command(0, 0, (10u << 10) | ((u32)i << 24));          // DISABLE SLOT (the controller stops using it)
    }
}
void usb_hotplug_poll() {
    if (!g_ok || g_sync) return;
    for (u32 p = 0; p < g_maxports && p < 256; p++) {
        u32 off = 0x400 + 0x10 * p, sc = rd32(g_op, off);
        bool connected = (sc & 1) != 0, have = false, only_msc = false;
        for (int i = 1; i < MAX_SLOT; i++) if (g_dev[i].used && g_dev[i].port == p) { have = true; if (g_dev[i].msc) only_msc = true; }
        if (!connected && have) { g_sync++; remove_port_devices(p); g_sync--; }
        if (!connected) { g_port_tries[p] = 0; continue; }
        if (have || only_msc || g_port_tries[p] >= 2) continue;
        g_port_tries[p]++;
        wait_ms(100);                                        // a plugged-in device needs a moment before it can be reset
        g_sync++; bool ok = bring_up_port(p); g_sync--;
        if (ok) g_port_tries[p] = 2;                         // set up: do not try again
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
    measure_ms();
    if (!g_pool) {                                           // 64 KB aligned, so no buffer in it crosses a 64 KB line by surprise
        __UINTPTR_TYPE__ raw = (__UINTPTR_TYPE__)kmalloc(POOL_SIZE + 0x10000);
        if (!raw) { note("no memory for USB. "); return false; }
        g_pool = (u8*)((raw + 0xFFFF) & ~(__UINTPTR_TYPE__)0xFFFF);
    }
    for (u32 bus = 0; bus < 255 && !g_ok; bus++) for (u32 dev = 0; dev < 32 && !g_ok; dev++) for (u32 fn = 0; fn < 8 && !g_ok; fn++) {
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
        if (g_maxslots > MAX_SLOT - 1) g_maxslots = MAX_SLOT - 1;
        g_nctrl++;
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
        zero(g_pool, POOL_SIZE); g_pool_used = 0; zero(g_dev, sizeof(g_dev)); g_ecm = 0; g_ecm_rx = 0; g_ecm_tx = 0; g_ecm_head = g_ecm_tail = 0;   // (a second try on another controller starts the Ethernet adapter search again)
        wr32(g_op, 0x38, g_maxslots);
        g_dcbaa = (u64*)pool_alloc(2048, 64);
        u32 nscratch = (((hcs2 >> 21) & 31) << 5) | ((hcs2 >> 27) & 31);
        if (nscratch) {
            // the controller's own work space: real ones ask for up to several hundred 4 KB pages, so they come straight from the heap
            u64* sp = (u64*)pool_alloc(nscratch * 8, 64);
            __UINTPTR_TYPE__ pg = ((__UINTPTR_TYPE__)kmalloc(nscratch * 4096 + 4096) + 4095) & ~(__UINTPTR_TYPE__)4095;
            if (!sp || pg < 8192) { note("no memory for the scratchpad. "); continue; }
            zero((void*)pg, nscratch * 4096);
            for (u32 i = 0; i < nscratch; i++) sp[i] = (u64)(pg + i * 4096);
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
        g_sync++; scan_ports(); g_sync--;                    // (the timer must keep out until everything is set up)
        if (!g_kbd && !g_mouse && !g_msc) {   // nothing useful here: many PCs have two controllers, so stop this one and look further
            wr32(g_op, 0, rd32(g_op, 0) & ~1u); wait_ms(20);
            g_ok = false;
        }
    }
    return g_ok;
}

// Called by the 100 Hz timer: reads finished keyboard/mouse reports and repeats a held key.
void usb_tick() {
    if (!g_ok || g_sync) return;
    g_sync++;                                                // the timer must not re-enter while we are in here
    process_events();
    for (int i = 1; i < MAX_SLOT; i++) for (u32 k = 0; g_dev[i].used && k < g_dev[i].nhid; k++) {
        Hid& d = g_dev[i].hid[k];
        if (d.kind == 1 && d.held_key && ticks - d.held_since > 50 && ticks - d.last_rep >= 3) { d.last_rep = ticks; push_key(d.held_key, true); }   // 500 ms, then about 33 per second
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
    if (!g_ok) { cat(out, n, max, g_nctrl ? "USB: controller found, but no keyboard, mouse or flash drive on it. " : "USB: no xHCI controller started. "); cat(out, n, max, g_note); cat(out, n, max, "\n"); return n; }
    cat(out, n, max, "USB xHCI "); cat_num(out, n, max, g_vendor, 16); cat(out, n, max, ":"); cat_num(out, n, max, g_device, 16);
    cat(out, n, max, " ports "); cat_num(out, n, max, g_maxports); cat(out, n, max, ", devices "); cat_num(out, n, max, g_nports_dev); cat(out, n, max, ", hubs "); cat_num(out, n, max, g_nhubs);
    cat(out, n, max, ", controllers tried "); cat_num(out, n, max, g_nctrl); cat(out, n, max, ", CPU "); cat_num(out, n, max, g_ms / 1000); cat(out, n, max, " MHz (CPUID says "); cat_num(out, n, max, g_ms_cpuid / 1000); cat(out, n, max, ", tick check "); cat_num(out, n, max, g_ms_ticks / 1000); cat(out, n, max, ")\n");
    cat(out, n, max, g_kbd ? " keyboard: yes\n" : " keyboard: none\n");
    if (g_ecm) { cat(out, n, max, " ethernet adapter: yes (USB, CDC-ECM), frames in "); cat_num(out, n, max, g_ecm_rx_n); cat(out, n, max, " out "); cat_num(out, n, max, g_ecm_tx_n); cat(out, n, max, " errors "); cat_num(out, n, max, g_ecm_err); cat(out, n, max, "\n"); }
    else cat(out, n, max, " ethernet adapter: none (USB)\n");
    cat(out, n, max, g_mouse ? " mouse: yes\n" : " mouse: none\n");
    if (usb_msc_present()) { cat(out, n, max, " flash drive: "); cat_num(out, n, max, g_msc_blocks / 2048); cat(out, n, max, " MB, system partition "); cat(out, n, max, g_sys_start ? "yes" : "NO"); cat(out, n, max, ", data partition "); cat(out, n, max, g_data_start ? "yes\n" : "NO\n"); }
    else cat(out, n, max, " flash drive: none\n");
    if (g_note[0]) { cat(out, n, max, " notes: "); cat(out, n, max, g_note); cat(out, n, max, "\n"); }
    return n;
}
