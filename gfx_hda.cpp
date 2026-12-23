// gfx_hda.cpp - Intel HD Audio driver. See gfx_hda.h.
// The chip has two halves: the controller (moves sound from memory, on the PCI bus) and one or more codecs (turn it into a signal for the
// speakers). We talk to a codec by putting 32-bit commands ("verbs") in a ring in memory; it answers in a second ring.
// A codec is a little network of parts ("widgets"): DAC -> mixer / selector -> pin (the socket or the speaker). We look for a way from every
// output pin back to one DAC and open everything on that way.
#include "gfx.h"
#include "gfx_hda.h"
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;

void* kmalloc(unsigned int size);                                   // kernel.cpp
extern volatile unsigned int ticks;                                 // kernel.cpp: 100 per second
static inline void io_out32(u16 port, u32 v) { asm volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32  io_in32(u16 port) { u32 v; asm volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static u32 pci_rd(u32 b, u32 d, u32 f, u32 off) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); return io_in32(0xCFC); }
static void pci_wr(u32 b, u32 d, u32 f, u32 off, u32 v) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); io_out32(0xCFC, v); }
static inline u64 tsc() { u32 lo, hi; asm volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
#define TSC_MS 5000000ull                                           // at least 1 ms on any CPU up to 5 GHz
static void wait_ms(u32 ms) { u64 e = tsc() + ms * TSC_MS; while (tsc() < e) { } }
static inline void barrier() { asm volatile ("" : : : "memory"); }

static volatile u8* R = 0;                                          // the controller's registers
static inline u32 r32(u32 o) { return *(volatile u32*)(R + o); }
static inline u16 r16(u32 o) { return *(volatile u16*)(R + o); }
static inline u8  r8(u32 o)  { return *(volatile u8*)(R + o); }
static inline void w32(u32 o, u32 v) { *(volatile u32*)(R + o) = v; }
static inline void w16(u32 o, u16 v) { *(volatile u16*)(R + o) = v; }
static inline void w8(u32 o, u8 v)   { *(volatile u8*)(R + o) = v; }

#define OUT_SIZE 65536                                              // our own ring: 64 KB = 0.37 seconds of 44100 Hz stereo
#define OUT_RATE 44100
static u8* g_mem = 0;                                               // one block: OUT ring (64 KB), then command ring, answer ring, buffer list
static short* g_out = 0; static u32* g_corb = 0; static volatile u32* g_rirb = 0; static u32* g_bdl = 0;
static u32 g_corb_n = 256, g_rirb_n = 256, g_rirb_rd = 0;
static u32 g_sd = 0;                                                // register offset of our output stream
static bool g_tried = false, g_ok = false;
static u32 g_vendor = 0, g_codec_id = 0, g_pins = 0, g_codec = 0, g_dac = 0;
static char g_note[120];
static void note(const char* s) { int n = 0; while (g_note[n]) n++; for (int i = 0; s[i] && n < 118; i++) g_note[n++] = s[i]; g_note[n] = 0; }

#if defined(__x86_64__)
// Registers above 4 GB: show their 2 MB page at virtual 0xFF600000 (0xFF800000 and 0xFFC00000 belong to the NVMe and USB drivers).
static volatile u8* map_high(u64 phys) {
    u64 cr3; asm volatile ("mov %%cr3, %0" : "=r"(cr3));
    u64* pml4 = (u64*)(__UINTPTR_TYPE__)(cr3 & ~0xFFFULL);
    u64* pdpt = (u64*)(__UINTPTR_TYPE__)(pml4[0] & 0x000FFFFFFFFFF000ULL);
    u64* pd = (u64*)(__UINTPTR_TYPE__)(pdpt[3] & 0x000FFFFFFFFFF000ULL);
    pd[507] = (phys & ~0x1FFFFFULL) | 0x93ULL | (1ULL << 63);       // present, writable, uncached, 2 MB page, no-execute
    asm volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
    return (volatile u8*)(__UINTPTR_TYPE__)(0xFF600000ULL + (phys & 0x1FFFFFULL));
}
#endif

// ---- talking to a codec ----
// sends one command to widget "nid" of codec "c" and returns the answer (0xFFFFFFFF if none came)
static u32 verb(u32 c, u32 nid, u32 v) {
    u32 wp = (r16(0x48) + 1u) % g_corb_n;
    g_corb[wp] = (c << 28) | (nid << 20) | v;
    barrier(); w16(0x48, (u16)wp);
    u64 end = tsc() + 50 * TSC_MS;
    while (tsc() < end) {
        if ((r16(0x58) & 0xFF) == g_rirb_rd) continue;              // nothing new in the answer ring
        g_rirb_rd = (g_rirb_rd + 1) % g_rirb_n;
        w8(0x5D, 5);                                                // "seen it" (some controllers stop until this is written)
        if (g_rirb[g_rirb_rd * 2 + 1] & 0x10) continue;             // not an answer: a codec telling us something by itself
        return g_rirb[g_rirb_rd * 2];
    }
    return 0xFFFFFFFF;
}
static u32 param(u32 c, u32 nid, u32 id) { return verb(c, nid, 0xF0000 | id); }

struct Widget { u8 type; u8 nconn; u16 conn[16]; u32 caps; };       // type: 0 DAC, 1 ADC, 2 mixer, 3 selector, 4 pin
static Widget g_w[128];
static u32 g_afg_amp = 0;

static void read_connections(u32 c, u32 nid, Widget& w) {
    w.nconn = 0;
    if (!(w.caps & (1u << 8))) return;
    u32 len = param(c, nid, 0x0E); bool longf = (len & 0x80) != 0; len &= 0x7F;
    u32 per = longf ? 2 : 4, bits = longf ? 16 : 8, prev = 0;
    for (u32 i = 0; i < len; i += per) {
        u32 a = verb(c, nid, 0xF0200 | i);
        for (u32 k = 0; k < per && i + k < len; k++) {
            u32 e = (a >> (k * bits)) & ((1u << bits) - 1);
            u32 range = e >> (bits - 1), id = e & ((1u << (bits - 1)) - 1);
            if (range) { for (u32 x = prev + 1; x <= id && w.nconn < 16; x++) w.conn[w.nconn++] = (u16)x; }   // "everything from the last one up to id"
            else if (w.nconn < 16) w.conn[w.nconn++] = (u16)id;
            prev = id;
        }
    }
}
// opens the volume of a widget completely (0 dB). dir_out: its output side, otherwise input number idx
static void open_amp(u32 c, u32 nid, bool dir_out, u32 idx) {
    u32 caps = g_w[nid].caps;
    if (!(caps & (dir_out ? 4u : 2u))) return;                      // it has no volume control there
    u32 a = (caps & 8) ? param(c, nid, dir_out ? 0x12 : 0x0D) : g_afg_amp;
    u32 zero_db = a & 0x7F;
    verb(c, nid, 0x30000 | (dir_out ? 0x8000 : 0x4000) | 0x3000 | (dir_out ? 0 : idx << 8) | zero_db);   // left + right, not muted
}
// finds a way from widget nid down to a DAC (want = a certain DAC, 0 = any) and opens it; returns the DAC or 0
static u32 open_path(u32 c, u32 nid, u32 want, int depth) {
    if (nid == 0 || nid >= 128 || depth > 6) return 0;
    Widget& w = g_w[nid];
    if (w.type == 0) {
        if ((want && want != nid) || (w.caps & (1u << 9))) return 0;                   // (bit 9 = digital: HDMI, not for us)
        verb(c, nid, 0x70500); open_amp(c, nid, true, 0);
        return nid;
    }
    if (w.type != 2 && w.type != 3 && !(w.type == 4 && depth == 0)) return 0;
    for (u32 i = 0; i < w.nconn; i++) {
        u32 d = open_path(c, w.conn[i], want, depth + 1);
        if (!d) continue;
        verb(c, nid, 0x70500);                                      // power on
        if (w.type != 2 && w.nconn > 1) verb(c, nid, 0x70100 | i);  // choose this input (a mixer takes all of them)
        if (w.type != 4) open_amp(c, nid, false, i);
        open_amp(c, nid, true, 0);
        return d;
    }
    return 0;
}

static bool setup_codec(u32 c) {
    u32 id = param(c, 0, 0);
    if (id == 0xFFFFFFFF || id == 0) return false;
    u32 sub = param(c, 0, 4), first = (sub >> 16) & 0xFF, cnt = sub & 0xFF;
    for (u32 fg = first; fg < first + cnt; fg++) {
        if ((param(c, fg, 5) & 0xFF) != 1) continue;                // 1 = audio function group
        verb(c, fg, 0x70500); wait_ms(10);                          // power on
        g_afg_amp = param(c, fg, 0x12);
        u32 s2 = param(c, fg, 4), w0 = (s2 >> 16) & 0xFF, wn = s2 & 0xFF;
        for (int i = 0; i < 128; i++) { g_w[i].type = 15; g_w[i].nconn = 0; g_w[i].caps = 0; }
        for (u32 n = w0; n < w0 + wn && n < 128; n++) { g_w[n].caps = param(c, n, 9); g_w[n].type = (g_w[n].caps >> 20) & 15; read_connections(c, n, g_w[n]); }
        u32 dac = 0, pins = 0;
        for (u32 n = w0; n < w0 + wn && n < 128; n++) {
            if (g_w[n].type != 4 || (g_w[n].caps & (1u << 9))) continue;
            u32 pc = param(c, n, 0x0C), cfg = verb(c, n, 0xF1C00);
            u32 dev = (cfg >> 20) & 15;                             // 0 line out, 1 speaker, 2 headphones
            if (!(pc & 0x10) || (cfg >> 30) == 1 || dev > 2) continue;   // cannot play, or the PC maker says nothing is connected here
            u32 d = open_path(c, n, dac, 0);
            if (!d && dac) {                                        // it only reaches another DAC: that one plays the same stream too
                d = open_path(c, n, 0, 0);
                if (d) { verb(c, d, 0x20000 | 0x4011); verb(c, d, 0x70610); }
            }
            if (!d) continue;
            if (!dac) dac = d;
            verb(c, n, 0x70700 | 0x40 | ((dev == 2 && (pc & 8)) ? 0x80 : 0));      // output on (+ headphone power)
            if (pc & 0x10000) verb(c, n, 0x70C02);                  // switch the external amplifier on
            pins++;
        }
        if (!dac) continue;
        verb(c, dac, 0x20000 | 0x4011);                             // format: 44100 Hz, 16 bit, 2 channels
        verb(c, dac, 0x70610);                                      // listen to stream 1, channel 0
        g_codec = c; g_dac = dac; g_pins = pins; g_codec_id = id;
        return true;
    }
    return false;
}

static bool start_controller() {
    w32(0x08, 0);                                                   // reset
    u64 e = tsc() + 100 * TSC_MS; while ((r32(0x08) & 1) && tsc() < e) { }
    wait_ms(1);
    w32(0x08, 1);
    e = tsc() + 100 * TSC_MS; while (!(r32(0x08) & 1) && tsc() < e) { }
    if (!(r32(0x08) & 1)) { note("controller did not start. "); return false; }
    wait_ms(5);                                                     // the codecs report themselves
    w32(0x20, 0);                                                   // no interrupts
    u8 z = r8(0x4C); w8(0x4C, z & ~2); w8(0x5C, r8(0x5C) & ~2);     // stop both rings
    // ring sizes: 256 entries if the chip can, otherwise 16 or 2
    u8 cs = r8(0x4E); u32 cv = (cs & 0x40) ? 2 : (cs & 0x20) ? 1 : 0; g_corb_n = cv == 2 ? 256 : cv == 1 ? 16 : 2; w8(0x4E, (u8)((cs & 0xFC) | cv));
    u8 rs = r8(0x5E); u32 rv = (rs & 0x40) ? 2 : (rs & 0x20) ? 1 : 0; g_rirb_n = rv == 2 ? 256 : rv == 1 ? 16 : 2; w8(0x5E, (u8)((rs & 0xFC) | rv));
    w32(0x40, (u32)(__UINTPTR_TYPE__)g_corb); w32(0x44, 0);
    w32(0x50, (u32)(__UINTPTR_TYPE__)g_rirb); w32(0x54, 0);
    w16(0x48, 0);
    w16(0x4A, 0x8000); e = tsc() + 10 * TSC_MS; while (!(r16(0x4A) & 0x8000) && tsc() < e) { }
    w16(0x4A, 0);      e = tsc() + 10 * TSC_MS; while ((r16(0x4A) & 0x8000) && tsc() < e) { }
    w16(0x58, 0x8000); w16(0x5A, 1); g_rirb_rd = 0;
    w8(0x4C, 2); w8(0x5C, 3);                                       // run (the 1 lets the "answer arrived" flag work; nothing interrupts us)
    return true;
}

bool hda_init() {
    if (g_tried) return g_ok;
    g_tried = true; g_note[0] = 0;
    for (u32 bus = 0; bus < 255 && !g_ok; bus++) for (u32 dev = 0; dev < 32 && !g_ok; dev++) for (u32 fn = 0; fn < 8 && !g_ok; fn++) {
        u32 id = pci_rd(bus, dev, fn, 0); if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
        if ((pci_rd(bus, dev, fn, 8) >> 16) != 0x0403) continue;    // multimedia, HD Audio
        u32 bar = pci_rd(bus, dev, fn, 0x10); if (bar & 1) continue;
        u32 hi = (((bar >> 1) & 3) == 2) ? pci_rd(bus, dev, fn, 0x14) : 0, base = bar & ~0xFu;
        if (!base && !hi) continue;
        R = (volatile u8*)(__UINTPTR_TYPE__)base;
        if (hi) {
#if defined(__x86_64__)
            R = map_high(((u64)hi << 32) | base);
#else
            note("sound chip is above 4 GB (needs the 64-bit kernel). "); continue;
#endif
        }
        pci_wr(bus, dev, fn, 4, (pci_rd(bus, dev, fn, 4) & 0xFFFF) | 6);   // memory space + bus master
        g_vendor = id;
        if (!g_mem) {
            __UINTPTR_TYPE__ raw = (__UINTPTR_TYPE__)kmalloc(OUT_SIZE + 0x2000 + 4096);
            if (!raw) { note("no memory for sound. "); return false; }
            g_mem = (u8*)((raw + 4095) & ~(__UINTPTR_TYPE__)4095);
            g_out = (short*)g_mem; g_corb = (u32*)(g_mem + OUT_SIZE); g_rirb = (volatile u32*)(g_mem + OUT_SIZE + 0x800); g_bdl = (u32*)(g_mem + OUT_SIZE + 0x1000);
        }
        for (u32 i = 0; i < OUT_SIZE + 0x2000; i++) g_mem[i] = 0;
        if (!start_controller()) continue;
        u32 have = r16(0x0E);                                       // one bit per codec that is there
        for (u32 c = 0; c < 15 && !g_ok; c++) if ((have >> c) & 1) g_ok = setup_codec(c);
        if (!g_ok) { note("no codec with a speaker or headphone output (HDMI only?). "); w32(0x08, 0); continue; }   // PCs often have a second chip for HDMI
        g_sd = 0x80 + 0x20 * ((r16(0) >> 8) & 15);                  // our stream: the first output one, right after the input ones
    }
    return g_ok;
}

// ---- playing ----
static const u8* g_src = 0; static u32 g_src_size = 0, g_rate = 44100, g_frame = 4;    // the source ring and what is in it
static u32 g_src_taken = 0;            // source bytes already copied into our ring
static u32 g_frac = 0;                 // place between two source samples, 0..OUT_RATE-1
static u32 g_put = 0, g_played = 0;    // output frames (one frame = left + right = 4 bytes): copied so far, played so far
static u32 g_last = 0;                 // last position the chip told us
static u32 g_base = 0;                 // what its position counter said when we started (some chips do not go back to 0 for a new song)
static u32 g_acc = 0, g_src_played = 0;// source frames played so far (g_acc = the remainder)
static int g_vol = 12; static bool g_run = false;
#define OUT_FRAMES (OUT_SIZE / 4)

void hda_volume(int v) { g_vol = v < 0 ? 0 : v > 15 ? 15 : v; }

static int src_sample(u32 byte_at, u32 ch) {                        // one 16-bit sample; ch 0 left, 1 right (mono: the same twice)
    u32 o = (byte_at + (g_frame == 4 ? ch * 2 : 0)) % g_src_size;
    return (short)(g_src[o] | (g_src[o + 1] << 8));
}
void hda_feed(u32 written) {
    if (!g_run) return;
    hda_pos();
    if ((int)(g_played - g_put) > 0) {                              // the PC was busy too long and the chip ran past our sound: skip ahead
        g_put = g_played + 64; g_src_taken = g_src_played * g_frame; g_frac = 0;
    }
    u32 room = OUT_FRAMES - 64 - (g_put - g_played);                // keep a little distance from the play position
    if (g_put - g_played > OUT_FRAMES - 64) room = 0;
    while (room) {
        if (written - g_src_taken < 2 * g_frame) break;             // need this sample and the next one
        for (u32 ch = 0; ch < 2; ch++) {
            int a = src_sample(g_src_taken, ch), b = src_sample(g_src_taken + g_frame, ch);
            int s = a + (b - a) / 2 * (int)(g_frac >> 1) / (OUT_RATE / 4);   // a straight line between the two (halved twice so it fits in 32 bits)
            g_out[(g_put % OUT_FRAMES) * 2 + ch] = (short)(s * g_vol / 15);
        }
        g_put++; room--;
        g_frac += g_rate;
        while (g_frac >= OUT_RATE) { g_frac -= OUT_RATE; g_src_taken += g_frame; }
    }
    for (u32 i = 0; i < 64 && room; i++) { u32 k = (g_put + i) % OUT_FRAMES; g_out[k * 2] = g_out[k * 2 + 1] = 0; }   // silence behind the end, not old sound
    barrier();
}
unsigned int hda_pos() {
    if (!g_run) return 0;
    u32 p = (r32(g_sd + 4) / 4 + OUT_FRAMES - g_base) % OUT_FRAMES;  // where the chip is in our ring
    u32 d = (p + OUT_FRAMES - g_last) % OUT_FRAMES; g_last = p;
    g_played += d;
    g_acc += d * g_rate; g_src_played += g_acc / OUT_RATE; g_acc %= OUT_RATE;    // the same distance, counted in source samples
    return g_src_played % (g_src_size / g_frame) * g_frame;
}
static void run(bool on) {
    u32 v = r8(g_sd); w8(g_sd, (u8)(on ? (v | 2) : (v & ~2u)));
    u64 e = tsc() + 10 * TSC_MS; while (((r8(g_sd) & 2) != 0) != on && tsc() < e) { }
}
void hda_start(const unsigned char* src, unsigned int src_size, unsigned int rate, unsigned int chans, unsigned int written) {
    run(false);
    w8(g_sd, 1); u64 e = tsc() + 10 * TSC_MS; while (!(r8(g_sd) & 1) && tsc() < e) { }     // stream reset on ...
    w8(g_sd, 0); e = tsc() + 10 * TSC_MS; while ((r8(g_sd) & 1) && tsc() < e) { }          // ... and off
    g_src = src; g_src_size = src_size; g_rate = rate; g_frame = chans * 2;
    g_src_taken = 0; g_frac = 0; g_put = 0; g_played = 0; g_last = 0; g_acc = 0; g_src_played = 0;
    for (int i = 0; i < 4; i++) {                                   // the buffer list: our ring in 4 pieces of 16 KB
        g_bdl[i * 4] = (u32)(__UINTPTR_TYPE__)g_mem + (u32)i * (OUT_SIZE / 4); g_bdl[i * 4 + 1] = 0; g_bdl[i * 4 + 2] = OUT_SIZE / 4; g_bdl[i * 4 + 3] = 0;
    }
    for (u32 i = 0; i < OUT_SIZE / 2; i++) g_out[i] = 0;
    w8(g_sd + 3, 0x1C);                                             // clear old status bits
    w32(g_sd + 8, OUT_SIZE); w16(g_sd + 12, 3); w16(g_sd + 0x12, 0x4011);
    w32(g_sd + 0x18, (u32)(__UINTPTR_TYPE__)g_bdl); w32(g_sd + 0x1C, 0);
    w8(g_sd + 2, 1 << 4);                                           // stream number 1
    g_base = r32(g_sd + 4) / 4 % OUT_FRAMES;
    g_run = true;
    hda_feed(written);
    run(true);
}
void hda_pause(bool on) { if (g_run) run(!on); }
void hda_stop() { if (g_run) { run(false); g_run = false; } }

static void cat(char* o, int& n, int max, const char* s) { for (int i = 0; s[i] && n < max - 1; i++) o[n++] = s[i]; o[n] = 0; }
static void cat_num(char* o, int& n, int max, u32 v, u32 base) {
    char t[12]; int k = 0; do { t[k++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    while (k) { --k; if (n < max - 1) o[n++] = t[k]; } o[n] = 0;
}
int hda_report(char* out, int max) {
    int n = 0; out[0] = 0;
    if (!g_tried) {                                                 // not started yet: only look (reading PCI does not change anything)
        for (u32 bus = 0; bus < 255; bus++) for (u32 dev = 0; dev < 32; dev++) for (u32 fn = 0; fn < 8; fn++) {
            u32 id = pci_rd(bus, dev, fn, 0); if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
            if ((pci_rd(bus, dev, fn, 8) >> 16) != 0x0403) continue;
            cat(out, n, max, "HD Audio "); cat_num(out, n, max, id & 0xFFFF, 16); cat(out, n, max, ":"); cat_num(out, n, max, id >> 16, 16);
            cat(out, n, max, ", found (it starts the first time sound plays)\n");
            return n;
        }
        cat(out, n, max, "HD Audio: no sound chip found.\n");
        return n;
    }
    if (!g_vendor) { cat(out, n, max, "HD Audio: no sound chip found. "); cat(out, n, max, g_note); cat(out, n, max, "\n"); return n; }
    cat(out, n, max, "HD Audio "); cat_num(out, n, max, g_vendor & 0xFFFF, 16); cat(out, n, max, ":"); cat_num(out, n, max, g_vendor >> 16, 16);
    if (g_ok) { cat(out, n, max, ", codec "); cat_num(out, n, max, g_codec_id, 16); cat(out, n, max, ", outputs "); cat_num(out, n, max, g_pins, 10); cat(out, n, max, ", ready\n"); }
    else cat(out, n, max, ", not usable\n");
    if (g_note[0]) { cat(out, n, max, " notes: "); cat(out, n, max, g_note); cat(out, n, max, "\n"); }
    return n;
}
