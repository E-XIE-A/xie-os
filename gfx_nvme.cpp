// gfx_nvme.cpp - NVMe driver. See gfx_nvme.h. Polled; admin queue + one I/O queue pair of 8 entries; namespace 1 only.
#include "gfx.h"
#include "gfx_nvme.h"
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long long u64;

static inline void io_out32(u16 port, u32 v) { asm volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32  io_in32(u16 port) { u32 v; asm volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static u32 pci_rd(u32 b, u32 d, u32 f, u32 off) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); return io_in32(0xCFC); }
static void pci_wr(u32 b, u32 d, u32 f, u32 off, u32 v) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); io_out32(0xCFC, v); }
static inline u64 tsc() { u32 lo, hi; asm volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
#define TSC_MS 2000000ull
static inline u32 rd32(volatile u8* b, u32 o) { return *(volatile u32*)(b + o); }
static inline void wr32(volatile u8* b, u32 o, u32 v) { *(volatile u32*)(b + o) = v; }
static inline u64 rd64(volatile u8* b, u32 o) { return (u64)rd32(b, o) | ((u64)rd32(b, o + 4) << 32); }
static inline void wr64(volatile u8* b, u32 o, u64 v) { wr32(b, o, (u32)v); wr32(b, o + 4, (u32)(v >> 32)); }
static void zero(void* p, u32 n) { u8* a = (u8*)p; for (u32 i = 0; i < n; i++) a[i] = 0; }

static volatile u8* g_bar = 0;
static bool g_ok = false, g_ready = false;
static u32 g_vendor = 0, g_device = 0, g_stride = 4;
static char g_note[160];
static void note(const char* s) { int n = 0; while (g_note[n]) n++; for (int i = 0; s[i] && n < 158; i++) g_note[n++] = s[i]; g_note[n] = 0; }

#define QD 8
alignas(4096) static u8 g_asq[4096];
alignas(4096) static u8 g_acq[4096];
alignas(4096) static u8 g_isq[4096];
alignas(4096) static u8 g_icq[4096];
alignas(4096) static u8 g_buf[4096];
static u32 g_asq_t = 0, g_acq_h = 0, g_acq_p = 1, g_isq_t = 0, g_icq_h = 0, g_icq_p = 1, g_cid = 1;
static u64 g_sectors = 0; static u32 g_lbads = 0;
static u32 g_sys_start = 0, g_sys_size = 0, g_data_start = 0; static bool g_xie = false;

#if defined(__x86_64__)
// The controller's registers may sit above 4 GB: map their 2 MB page at virtual 0xFF800000 (firmware flash area, unused by XIE).
static volatile u8* map_high(u64 phys) {
    u64 cr3; asm volatile ("mov %%cr3, %0" : "=r"(cr3));
    u64* pml4 = (u64*)(__UINTPTR_TYPE__)(cr3 & ~0xFFFULL);
    u64* pdpt = (u64*)(__UINTPTR_TYPE__)(pml4[0] & 0x000FFFFFFFFFF000ULL);
    u64* pd = (u64*)(__UINTPTR_TYPE__)(pdpt[3] & 0x000FFFFFFFFFF000ULL);
    pd[508] = (phys & ~0x1FFFFFULL) | 0x93ULL | (1ULL << 63);
    pd[509] = ((phys & ~0x1FFFFFULL) + 0x200000ULL) | 0x93ULL | (1ULL << 63);     // the doorbells sit 4 KB in; the next 2 MB too, to be safe
    asm volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
    return (volatile u8*)(__UINTPTR_TYPE__)(0xFF800000ULL + (phys & 0x1FFFFFULL));
}
#endif

// submit one command to a queue and wait for its completion. returns the status field (0 = success), or 0xFFFF on timeout
static u32 submit(bool admin, u32 opc, u32 nsid, u64 prp1, u32 d10, u32 d11, u32 d12) {
    u8* sq = admin ? g_asq : g_isq; u32& tail = admin ? g_asq_t : g_isq_t;
    u32* e = (u32*)(sq + tail * 64); zero(e, 64);
    u32 cid = g_cid++ & 0xFFFF; if (!cid) cid = g_cid++ & 0xFFFF;
    e[0] = opc | (cid << 16); e[1] = nsid; e[6] = (u32)prp1; e[7] = (u32)(prp1 >> 32); e[10] = d10; e[11] = d11; e[12] = d12;
    tail = (tail + 1) % QD;
    asm volatile ("" : : : "memory");
    wr32(g_bar, 0x1000 + (admin ? 0 : 2) * g_stride, tail);          // submission queue tail doorbell
    u8* cq = admin ? g_acq : g_icq; u32& head = admin ? g_acq_h : g_icq_h; u32& phase = admin ? g_acq_p : g_icq_p;
    u64 end = tsc() + 3000ull * TSC_MS;
    for (;;) {
        volatile u32* c = (volatile u32*)(cq + head * 16);
        if (((c[3] >> 16) & 1) == phase) {
            u32 st = (c[3] >> 17) & 0x7FFF;
            head = (head + 1) % QD; if (head == 0) phase ^= 1;
            wr32(g_bar, 0x1000 + (admin ? 1 : 3) * g_stride, head);  // completion queue head doorbell
            return st;
        }
        if (tsc() > end) return 0xFFFF;
    }
}

// One 512-byte sector. Disks with 4096-byte sectors can only move 8 of ours at a time: reading takes our piece out of the big sector,
// writing reads the big sector, changes our piece and writes the whole thing back.
// lba always counts in 512-byte steps from the start of the disk, whatever the disk's own sector size is.
static u32 g_have = 0xFFFFFFFF;                          // which big sector is in g_buf right now (0xFFFFFFFF = none)
static bool rw(u32 lba, void* buf, bool write) {
    if (!g_ready) return false;
    u32 shift = g_lbads - 9;                             // 0 for 512-byte disks, 3 for 4096-byte disks
    u32 big = lba >> shift, off = (lba & ((1u << shift) - 1)) * 512;
    u8* b = (u8*)buf;
    if ((!write || shift) && !(shift && g_have == big)) {
        g_have = 0xFFFFFFFF;
        if (submit(false, 0x02, 1, (u64)(__UINTPTR_TYPE__)g_buf, big, 0, 0) != 0) return false;
        if (shift) g_have = big;
    }
    if (!write) { for (int i = 0; i < 512; i++) b[i] = g_buf[off + i]; return true; }
    g_have = 0xFFFFFFFF;                                 // (if the write fails we no longer trust the copy in memory)
    for (int i = 0; i < 512; i++) g_buf[off + i] = b[i];
    if (submit(false, 0x01, 1, (u64)(__UINTPTR_TYPE__)g_buf, big, 0, 0) != 0) return false;
    if (shift) g_have = big;
    return true;
}

static void scan_mbr() {
    static u8 mbr[512] __attribute__((aligned(64)));
    if (!rw(0, mbr, false) || mbr[510] != 0x55 || mbr[511] != 0xAA) return;
    for (int i = 0; i < 4; i++) {
        u8* p = mbr + 446 + 16 * i; u32 start = *(u32*)(p + 8), size = *(u32*)(p + 12);
        if (p[4] == 0xDA && !g_sys_start) { g_sys_start = start; g_sys_size = size; g_xie = true; }
        if ((p[4] == 0x0B || p[4] == 0x0C || p[4] == 0xDB) && !g_data_start) g_data_start = start;
    }
}

bool nvme_init() {
    g_note[0] = 0;
    for (u32 bus = 0; bus < 16 && !g_ok; bus++) for (u32 dev = 0; dev < 32 && !g_ok; dev++) for (u32 fn = 0; fn < 8 && !g_ok; fn++) {
        u32 id = pci_rd(bus, dev, fn, 0); if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
        if ((pci_rd(bus, dev, fn, 8) >> 8) != 0x010802) continue;        // mass storage, NVM, NVMe
        u32 bar0 = pci_rd(bus, dev, fn, 0x10); if (bar0 & 1) continue;
        u32 bar_hi = (((bar0 >> 1) & 3) == 2) ? pci_rd(bus, dev, fn, 0x14) : 0;
        u32 base = bar0 & ~0xFu; if (!base && !bar_hi) continue;
        volatile u8* win = (volatile u8*)(__UINTPTR_TYPE__)base;
        if (bar_hi) {
#if defined(__x86_64__)
            win = map_high(((u64)bar_hi << 32) | base);
#else
            note("NVMe BAR is above 4 GB (needs the 64-bit kernel). "); continue;
#endif
        }
        pci_wr(bus, dev, fn, 4, pci_rd(bus, dev, fn, 4) | 6);
        g_vendor = id & 0xFFFF; g_device = id >> 16; g_bar = win; g_ok = true;
        u64 cap = rd64(g_bar, 0); g_stride = 4u << ((cap >> 32) & 0xF);
        u32 timeout_ms = (u32)(((cap >> 24) & 0xFF) * 500 + 500);
        if (!(((cap >> 37) & 0xFF) & 1)) { note("NVMe: NVM command set not offered. "); return true; }
        // reset
        wr32(g_bar, 0x14, rd32(g_bar, 0x14) & ~1u);
        u64 end = tsc() + (u64)timeout_ms * TSC_MS;
        while (rd32(g_bar, 0x1C) & 1) if (tsc() > end) { note("NVMe would not reset. "); return true; }
        zero(g_asq, 4096); zero(g_acq, 4096); zero(g_isq, 4096); zero(g_icq, 4096);
        wr32(g_bar, 0x24, ((QD - 1) << 16) | (QD - 1));
        wr64(g_bar, 0x28, (u64)(__UINTPTR_TYPE__)g_asq); wr64(g_bar, 0x30, (u64)(__UINTPTR_TYPE__)g_acq);
        wr32(g_bar, 0x14, 1u | (6u << 16) | (4u << 20));                     // enable, 64-byte entries, 16-byte entries, 4 KB pages, NVM command set
        end = tsc() + (u64)timeout_ms * TSC_MS;
        while (!(rd32(g_bar, 0x1C) & 1)) { if (rd32(g_bar, 0x1C) & 2) { note("NVMe fatal status. "); return true; } if (tsc() > end) { note("NVMe would not start. "); return true; } }
        // I/O queues: completion first, then submission
        if (submit(true, 0x05, 0, (u64)(__UINTPTR_TYPE__)g_icq, 1u | ((QD - 1) << 16), 1u, 0) != 0) { note("NVMe: create I/O completion queue failed. "); return true; }
        if (submit(true, 0x01, 0, (u64)(__UINTPTR_TYPE__)g_isq, 1u | ((QD - 1) << 16), 1u | (1u << 16), 0) != 0) { note("NVMe: create I/O submission queue failed. "); return true; }
        // identify namespace 1
        zero(g_buf, 4096);
        if (submit(true, 0x06, 1, (u64)(__UINTPTR_TYPE__)g_buf, 0, 0, 0) != 0) { note("NVMe: no namespace 1. "); return true; }
        g_sectors = *(u64*)g_buf;
        u32 fmt = g_buf[26] & 0xF; g_lbads = g_buf[128 + 4 * fmt + 2];
        if (g_lbads != 9 && g_lbads != 12) { note("NVMe disk has a strange sector size (only 512 and 4096 work). "); return true; }
        g_ready = true;
        scan_mbr();
    }
    return g_ok;
}

bool nvme_present() { return g_ok; }
bool nvme_sys_present() { return g_xie; }
// ---- for the installer (gfx_install.cpp) only: same rule as SATA ----
static bool g_unlock = false;
bool nvme_disk_info(unsigned int* sectors, unsigned int* sector_bytes, bool* is_xie) {
    if (!g_ready) return false;
    u64 s = g_sectors << (g_lbads - 9);                  // in 512-byte steps
    *sectors = (s >> 32) ? 0xFFFFFFFFu : (unsigned int)s;
    *sector_bytes = 1u << g_lbads; *is_xie = g_xie;
    return true;
}
bool nvme_raw_read(unsigned int lba, void* buf) { return rw(lba, buf, false); }
bool nvme_raw_write(unsigned int lba, const void* buf) { return g_unlock && rw(lba, (void*)buf, true); }
void nvme_install_unlock(bool on) { g_unlock = on; }
bool nvme_xie_write(unsigned int lba, const void* buf) { return g_xie && rw(lba, (void*)buf, true); }   // whole XIE disk only

bool nvme_sys_read(unsigned int lba, void* buf) { return g_xie && lba < g_sys_size && rw(g_sys_start + lba, buf, false); }
bool nvme_sys_write(unsigned int lba, const void* buf) { return g_xie && lba < g_sys_size && rw(g_sys_start + lba, (void*)buf, true); }
unsigned int nvme_data_start() { return g_xie ? g_data_start : 0; }
bool nvme_data_read(unsigned int lba, void* buf) { return g_xie && g_data_start && rw(g_data_start + lba, buf, false); }
bool nvme_data_write(unsigned int lba, const void* buf) { return g_xie && g_data_start && rw(g_data_start + lba, (void*)buf, true); }

static void cat(char* o, int& n, int max, const char* s) { for (int i = 0; s[i] && n < max - 1; i++) o[n++] = s[i]; o[n] = 0; }
static void cat_num(char* o, int& n, int max, u32 v, int base = 10) {
    char t[12]; int k = 0; if (!v) t[k++] = '0'; while (v) { u32 dg = v % base; t[k++] = (char)(dg < 10 ? '0' + dg : 'a' + dg - 10); v /= base; }
    while (k) { if (n < max - 1) o[n++] = t[--k]; else --k; } o[n] = 0;
}
int nvme_report(char* out, int max) {
    int n = 0; out[0] = 0;
    if (!g_ok) { cat(out, n, max, "NVMe: no controller found. "); cat(out, n, max, g_note); cat(out, n, max, "\n"); return n; }
    cat(out, n, max, "NVMe "); cat_num(out, n, max, g_vendor, 16); cat(out, n, max, ":"); cat_num(out, n, max, g_device, 16);
    if (g_ready) { cat(out, n, max, ", "); cat_num(out, n, max, (u32)(g_sectors >> (20 - g_lbads))); cat(out, n, max, g_lbads == 12 ? " MB, 4096-byte sectors, " : " MB, "); cat(out, n, max, g_xie ? "XIE disk (system + data in use)\n" : "not an XIE disk (left alone)\n"); }
    else cat(out, n, max, ", not usable\n");
    if (g_note[0]) { cat(out, n, max, " notes: "); cat(out, n, max, g_note); cat(out, n, max, "\n"); }
    return n;
}
