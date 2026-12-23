// gfx_ahci.cpp - AHCI (SATA) driver. See gfx_ahci.h. Polled, no interrupts, one command slot, one sector per command.
#include "gfx.h"
#include "gfx_ahci.h"
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;

static inline void io_out32(u16 port, u32 v) { asm volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32  io_in32(u16 port) { u32 v; asm volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static u32 pci_rd(u32 b, u32 d, u32 f, u32 off) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); return io_in32(0xCFC); }
static void pci_wr(u32 b, u32 d, u32 f, u32 off, u32 v) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); io_out32(0xCFC, v); }
static inline u64 tsc() { u32 lo, hi; asm volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
#define TSC_MS 2000000ull
static inline u32 rd(volatile u8* b, u32 o) { return *(volatile u32*)(b + o); }
static inline void wr(volatile u8* b, u32 o, u32 v) { *(volatile u32*)(b + o) = v; }
static void zero(void* p, u32 n) { u8* a = (u8*)p; for (u32 i = 0; i < n; i++) a[i] = 0; }

static volatile u8* g_hba = 0;
static bool g_ok = false;
static u32 g_vendor = 0, g_device = 0;
static char g_note[160];
static void note(const char* s) { int n = 0; while (g_note[n]) n++; for (int i = 0; s[i] && n < 158; i++) g_note[n++] = s[i]; g_note[n] = 0; }

// memory the controller reads and writes: one command list, one received-FIS area, one command table, one sector buffer per used port
struct PortMem {
    alignas(1024) u8 clb[1024];
    alignas(256) u8 fis[256];
    alignas(128) u8 ct[256];
    alignas(512) u8 buf[512];
};
#define MAXD 4
static PortMem g_pm[MAXD];
struct Disk { bool used; u32 port; u32 sectors_lo, sectors_hi; char model[41]; bool is_xie; u32 sys_start, sys_size, data_start; };
static Disk g_d[MAXD];
static int g_nd = 0, g_xie = -1;

static bool wait_clear(volatile u8* p, u32 off, u32 mask, u32 ms) {
    u64 end = tsc() + (u64)ms * TSC_MS;
    while (rd(p, off) & mask) if (tsc() > end) return false;
    return true;
}

static volatile u8* port_regs(u32 n) { return g_hba + 0x100 + 0x80 * n; }

static bool port_stop(volatile u8* p) {
    u32 c = rd(p, 0x18);
    if (c & (1u | 0x10 | 0x4000 | 0x8000)) {
        wr(p, 0x18, c & ~1u);                                 // ST off
        if (!wait_clear(p, 0x18, 0x8000, 600)) return false;  // CR clear
        wr(p, 0x18, rd(p, 0x18) & ~0x10u);                    // FRE off
        if (!wait_clear(p, 0x18, 0x4000, 600)) return false;  // FR clear
    }
    return true;
}
static bool port_start(volatile u8* p) {
    if (!wait_clear(p, 0x18, 0x8000, 600)) return false;
    wr(p, 0x18, rd(p, 0x18) | 0x10);                          // FRE
    wr(p, 0x18, rd(p, 0x18) | 1);                             // ST
    return true;
}

// one command with at most one data block. write=true: host to disk. cmd: 0xEC identify, 0x25 read dma ext, 0x35 write dma ext
static bool run_cmd(int di, u8 cmd, u32 lba, bool write, u32 count) {
    Disk& d = g_d[di]; PortMem& m = g_pm[di]; volatile u8* p = port_regs(d.port);
    wr(p, 0x10, 0xFFFFFFFFu); wr(p, 0x30, 0xFFFFFFFFu);       // clear old interrupt and error bits
    if (!wait_clear(p, 0x20, 0x88, 1000)) return false;       // not busy, no data request
    u32* h = (u32*)m.clb;                                     // command header 0
    h[0] = 5u | (write ? 0x40u : 0u) | (1u << 16);            // 5 dwords of FIS, one PRD entry
    h[1] = 0; h[2] = (u32)(__UINTPTR_TYPE__)m.ct; h[3] = 0;
    zero(m.ct, 0x90);
    u8* f = m.ct;
    f[0] = 0x27; f[1] = 0x80; f[2] = cmd; f[3] = 0;
    f[4] = lba & 0xFF; f[5] = (lba >> 8) & 0xFF; f[6] = (lba >> 16) & 0xFF; f[7] = (cmd == 0xEC) ? 0 : 0x40;
    f[8] = (lba >> 24) & 0xFF; f[9] = 0; f[10] = 0; f[11] = 0; f[12] = count & 0xFF; f[13] = 0;
    u32* prd = (u32*)(m.ct + 0x80);
    prd[0] = (u32)(__UINTPTR_TYPE__)m.buf; prd[1] = 0; prd[2] = 0; prd[3] = 511;     // 512 bytes
    asm volatile ("" : : : "memory");
    wr(p, 0x38, 1);                                           // issue slot 0
    u64 end = tsc() + 3000ull * TSC_MS;
    while (rd(p, 0x38) & 1) {
        if (rd(p, 0x10) & (1u << 30)) { wr(p, 0x10, 0xFFFFFFFFu); return false; }       // task file error
        if (tsc() > end) return false;
    }
    if (rd(p, 0x20) & 0x01) return false;                     // ERR in the task file
    asm volatile ("" : : : "memory");
    return true;
}

static bool disk_rw(int di, u32 lba, void* buf, bool write) {
    PortMem& m = g_pm[di]; u8* b = (u8*)buf;
    if (write) for (int i = 0; i < 512; i++) m.buf[i] = b[i];
    if (!run_cmd(di, write ? 0x35 : 0x25, lba, write, 1)) return false;
    if (!write) for (int i = 0; i < 512; i++) b[i] = m.buf[i];
    return true;
}

static void scan_mbr(int di) {
    static u8 mbr[512] __attribute__((aligned(64)));
    Disk& d = g_d[di];
    if (!disk_rw(di, 0, mbr, false) || mbr[510] != 0x55 || mbr[511] != 0xAA) return;
    for (int i = 0; i < 4; i++) {
        u8* p = mbr + 446 + 16 * i; u32 start = *(u32*)(p + 8), size = *(u32*)(p + 12);
        if (p[4] == 0xDA && !d.sys_start) { d.sys_start = start; d.sys_size = size; d.is_xie = true; }
        if ((p[4] == 0x0B || p[4] == 0x0C || p[4] == 0xDB) && !d.data_start) d.data_start = start;
    }
}

bool ahci_init() {
    g_note[0] = 0;
    for (u32 bus = 0; bus < 16 && !g_ok; bus++) for (u32 dev = 0; dev < 32 && !g_ok; dev++) for (u32 fn = 0; fn < 8 && !g_ok; fn++) {
        u32 id = pci_rd(bus, dev, fn, 0); if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
        u32 cls = pci_rd(bus, dev, fn, 8);
        if ((cls >> 8) != 0x010601) continue;                  // mass storage, SATA, AHCI 1.0
        u32 bar5 = pci_rd(bus, dev, fn, 0x24);
        if (bar5 & 1) continue;
        if (((bar5 >> 1) & 3) == 2) { note("AHCI BAR is 64-bit. "); }
        u32 base = bar5 & ~0xFu; if (!base) { note("AHCI has no BAR. "); continue; }
        pci_wr(bus, dev, fn, 4, pci_rd(bus, dev, fn, 4) | 6);        // memory space + bus master
        g_vendor = id & 0xFFFF; g_device = id >> 16;
        g_hba = (volatile u8*)(__UINTPTR_TYPE__)base;
        wr(g_hba, 0x04, rd(g_hba, 0x04) | 0x80000000u);              // AHCI enable
        u32 pi = rd(g_hba, 0x0C);
        g_ok = true;
        for (u32 n = 0; n < 32 && g_nd < MAXD; n++) {
            if (!(pi & (1u << n))) continue;
            volatile u8* p = port_regs(n);
            if ((rd(p, 0x28) & 0xF) == 3 && rd(p, 0x24) == 0xFFFFFFFFu && port_stop(p)) {   // a disk is there, but the firmware never woke it ("fast boot")
                zero(&g_pm[g_nd], sizeof(PortMem));
                wr(p, 0x00, (u32)(__UINTPTR_TYPE__)g_pm[g_nd].clb); wr(p, 0x04, 0);
                wr(p, 0x08, (u32)(__UINTPTR_TYPE__)g_pm[g_nd].fis); wr(p, 0x0C, 0);
                wr(p, 0x30, 0xFFFFFFFFu); wr(p, 0x18, rd(p, 0x18) | 0x16);                    // power on, spin up, receive the disk's first message
                wr(p, 0x2C, (rd(p, 0x2C) & ~0xFu) | 1);                                      // restart the cable link: the disk introduces itself again
                u64 e = tsc() + 10 * TSC_MS; while (tsc() < e) { }
                wr(p, 0x2C, rd(p, 0x2C) & ~0xFu);
                e = tsc() + 5000 * TSC_MS; while (rd(p, 0x24) == 0xFFFFFFFFu && tsc() < e) { }
            }
            u32 ssts = rd(p, 0x28);
            if ((ssts & 0xF) != 3 || ((ssts >> 8) & 0xF) != 1) continue;     // nothing plugged in / not active
            if (rd(p, 0x24) != 0x00000101) continue;                          // SATA disk only (not an optical drive)
            int di = g_nd;
            if (!port_stop(p)) { note("a SATA port would not stop. "); continue; }
            zero(&g_pm[di], sizeof(PortMem));
            wr(p, 0x00, (u32)(__UINTPTR_TYPE__)g_pm[di].clb); wr(p, 0x04, 0);
            wr(p, 0x08, (u32)(__UINTPTR_TYPE__)g_pm[di].fis); wr(p, 0x0C, 0);
            wr(p, 0x30, 0xFFFFFFFFu); wr(p, 0x10, 0xFFFFFFFFu); wr(p, 0x14, 0);   // no interrupts
            if (!port_start(p)) { note("a SATA port would not start. "); continue; }
            g_d[di].used = true; g_d[di].port = n;
            if (!run_cmd(di, 0xEC, 0, false, 0)) { note("a SATA disk did not answer IDENTIFY. "); g_d[di].used = false; continue; }
            u16* w = (u16*)g_pm[di].buf;
            g_d[di].sectors_lo = (u32)w[100] | ((u32)w[101] << 16); g_d[di].sectors_hi = (u32)w[102] | ((u32)w[103] << 16);
            if (!g_d[di].sectors_lo && !g_d[di].sectors_hi) g_d[di].sectors_lo = (u32)w[60] | ((u32)w[61] << 16);
            for (int i = 0; i < 20; i++) { g_d[di].model[2 * i] = (char)(w[27 + i] >> 8); g_d[di].model[2 * i + 1] = (char)(w[27 + i] & 0xFF); }
            g_d[di].model[40] = 0;
            for (int i = 39; i >= 0 && g_d[di].model[i] == ' '; i--) g_d[di].model[i] = 0;
            g_nd++;
            scan_mbr(di);
            if (g_d[di].is_xie && g_xie < 0) g_xie = di;
        }
    }
    return g_ok;
}

bool ahci_present() { return g_ok; }
bool ahci_sys_present() { return g_xie >= 0; }
bool ahci_sys_read(unsigned int lba, void* buf) { if (g_xie < 0) return false; Disk& d = g_d[g_xie]; return lba < d.sys_size && disk_rw(g_xie, d.sys_start + lba, buf, false); }
bool ahci_sys_write(unsigned int lba, const void* buf) { if (g_xie < 0) return false; Disk& d = g_d[g_xie]; return lba < d.sys_size && disk_rw(g_xie, d.sys_start + lba, (void*)buf, true); }
unsigned int ahci_data_start() { return g_xie >= 0 ? g_d[g_xie].data_start : 0; }
bool ahci_data_read(unsigned int lba, void* buf) { if (g_xie < 0 || !g_d[g_xie].data_start) return false; return disk_rw(g_xie, g_d[g_xie].data_start + lba, buf, false); }
bool ahci_data_write(unsigned int lba, const void* buf) { if (g_xie < 0 || !g_d[g_xie].data_start) return false; return disk_rw(g_xie, g_d[g_xie].data_start + lba, (void*)buf, true); }

// ---- for the installer (gfx_install.cpp) only ----
// Reading any disk is harmless. Writing is refused unless the installer unlocked exactly this disk, after the user confirmed it.
static int g_unlock = -1;
int ahci_disk_count() { return g_nd; }
bool ahci_disk_info(int i, unsigned int* sectors, char* model, bool* is_xie) {
    if (i < 0 || i >= g_nd || !g_d[i].used) return false;
    *sectors = g_d[i].sectors_hi ? 0xFFFFFFFFu : g_d[i].sectors_lo;      // (XIE counts sectors in 32 bits: 2 TB is the most it can use)
    for (int k = 0; k < 41; k++) model[k] = g_d[i].model[k];
    *is_xie = g_d[i].is_xie;
    return true;
}
bool ahci_disk_in_use(int i) { return i == g_xie; }
bool ahci_raw_read(int i, unsigned int lba, void* buf) { return i >= 0 && i < g_nd && g_d[i].used && disk_rw(i, lba, buf, false); }
bool ahci_raw_write(int i, unsigned int lba, const void* buf) { return i >= 0 && i == g_unlock && g_d[i].used && disk_rw(i, lba, (void*)buf, true); }
void ahci_install_unlock(int i) { g_unlock = i; }
// whole-disk access to the XIE disk XIE runs from (drive encryption needs its partition list and header): never any other disk
bool ahci_xie_read(unsigned int lba, void* buf) { return g_xie >= 0 && disk_rw(g_xie, lba, buf, false); }
bool ahci_xie_write(unsigned int lba, const void* buf) { return g_xie >= 0 && disk_rw(g_xie, lba, (void*)buf, true); }
void ahci_install_lock() { g_unlock = -1; }

static void cat(char* o, int& n, int max, const char* s) { for (int i = 0; s[i] && n < max - 1; i++) o[n++] = s[i]; o[n] = 0; }
static void cat_num(char* o, int& n, int max, u32 v, int base = 10) {
    char t[12]; int k = 0; if (!v) t[k++] = '0'; while (v) { u32 dg = v % base; t[k++] = (char)(dg < 10 ? '0' + dg : 'a' + dg - 10); v /= base; }
    while (k) { if (n < max - 1) o[n++] = t[--k]; else --k; } o[n] = 0;
}
int ahci_report(char* out, int max) {
    int n = 0; out[0] = 0;
    if (!g_ok) { cat(out, n, max, "SATA (AHCI): no controller found. "); cat(out, n, max, g_note); cat(out, n, max, "\n"); return n; }
    cat(out, n, max, "SATA (AHCI) "); cat_num(out, n, max, g_vendor, 16); cat(out, n, max, ":"); cat_num(out, n, max, g_device, 16);
    cat(out, n, max, ", disks "); cat_num(out, n, max, (u32)g_nd); cat(out, n, max, "\n");
    for (int i = 0; i < g_nd; i++) {
        cat(out, n, max, " disk "); cat_num(out, n, max, (u32)i); cat(out, n, max, ": "); cat(out, n, max, g_d[i].model); cat(out, n, max, ", ");
        cat_num(out, n, max, (u32)(((u64)g_d[i].sectors_hi << 32 | g_d[i].sectors_lo) / 2048)); cat(out, n, max, " MB, ");
        cat(out, n, max, g_d[i].is_xie ? "XIE disk (system + data in use)\n" : "not an XIE disk (left alone)\n");
    }
    if (g_note[0]) { cat(out, n, max, " notes: "); cat(out, n, max, g_note); cat(out, n, max, "\n"); }
    return n;
}
