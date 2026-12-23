// gfx_acpi.cpp - looks through the ACPI tables (only reads, never writes). See gfx_acpi.h.
// The way in: a record called RSDP. The UEFI loader leaves its address at 0x5F20; with the old BIOS start it is found by searching
// 0xE0000..0xFFFFF for the text "RSD PTR ". RSDP -> XSDT/RSDT (a list of tables) -> FACP -> DSDT, plus the SSDTs.
// DSDT and SSDT hold "AML", small programs that describe devices. We do not run them; we only search them for device names.
#include "gfx_acpi.h"
typedef unsigned char u8; typedef unsigned int u32; typedef unsigned long long u64;
static inline void io_out32(unsigned short port, u32 v) { asm volatile ("outl %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32 io_in32(unsigned short port) { u32 v; asm volatile ("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static u32 pci_rd(u32 b, u32 d, u32 f, u32 off) { io_out32(0xCF8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (off & 0xFC)); return io_in32(0xCFC); }

static u32 rd32(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }
static bool same(const u8* p, const char* s) { for (int i = 0; s[i]; i++) if (p[i] != (u8)s[i]) return false; return true; }
// a table must lie in the low 4 GB (XIE can read only there) and be of a sane size
static const u8* table(u64 at) { if (!at || at >= 0xFFF00000ULL) return 0; const u8* t = (const u8*)(__UINTPTR_TYPE__)at; u32 n = rd32(t + 4); return (n < 36 || n > 0x400000) ? 0 : t; }

static const u8* find_rsdp() {
    volatile u32* rec = (volatile u32*)0x5F00;
    if (rec[7] == 0x32524353 && rec[9] == 0 && rec[8]) return (const u8*)(__UINTPTR_TYPE__)rec[8];   // from the UEFI loader
    for (u32 a = 0xE0000; a < 0x100000; a += 16) if (same((const u8*)(__UINTPTR_TYPE__)a, "RSD PTR ")) return (const u8*)(__UINTPTR_TYPE__)a;
    return 0;
}

// what we count while searching the AML
struct Found { u32 hid_i2c, i2c_amd, i2c_intel, tables; };
static void search(const u8* t, Found& f) {
    u32 n = rd32(t + 4); f.tables++;
    for (u32 i = 36; i + 8 <= n; i++) {
        // the touchpad/keyboard class "PNP0C50" is written either as text or as a packed number: 41 D0 0C 50
        if ((t[i] == 0x41 && t[i + 1] == 0xD0 && t[i + 2] == 0x0C && t[i + 3] == 0x50) || same(t + i, "PNP0C50") || same(t + i, "ACPI0C50")) f.hid_i2c++;
        if (same(t + i, "AMDI0010")) f.i2c_amd++;                       // AMD's I2C controller
        if (same(t + i, "INT33C2") || same(t + i, "INT3432") || same(t + i, "INT3433") || same(t + i, "80860F41")) f.i2c_intel++;   // Intel's (older names)
    }
}

static void cat(char* o, int& n, int max, const char* s) { for (int i = 0; s[i] && n < max - 1; i++) o[n++] = s[i]; o[n] = 0; }
static void cat_num(char* o, int& n, int max, u32 v) { char t[12]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) { --k; if (n < max - 1) o[n++] = t[k]; } o[n] = 0; }

int acpi_report(char* out, int max) {
    int n = 0; out[0] = 0;
    // I2C controllers on the PCI bus (Intel puts them there: class 0x0C, subclass 0x80)
    u32 pci_i2c = 0;
    for (u32 bus = 0; bus < 255; bus++) for (u32 dev = 0; dev < 32; dev++) for (u32 fn = 0; fn < 8; fn++) {
        u32 id = pci_rd(bus, dev, fn, 0); if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
        if ((pci_rd(bus, dev, fn, 8) >> 16) == 0x0C80) pci_i2c++;
    }
    const u8* rsdp = find_rsdp();
    if (!rsdp || !same(rsdp, "RSD PTR ")) { cat(out, n, max, "ACPI: tables not found. I2C-like PCI devices: "); cat_num(out, n, max, pci_i2c); cat(out, n, max, "\n"); return n; }
    Found f = { 0, 0, 0, 0 };
    bool x = rsdp[15] >= 2 && rd32(rsdp + 28) == 0 && rd32(rsdp + 24);  // ACPI 2.0 with an XSDT in the low 4 GB
    const u8* root = table(x ? rd32(rsdp + 24) : rd32(rsdp + 16));
    if (root) {
        u32 len = rd32(root + 4), step = x ? 8 : 4;
        for (u32 o = 36; o + step <= len; o += step) {
            if (x && rd32(root + o + 4)) continue;                      // above 4 GB
            const u8* t = table(rd32(root + o)); if (!t) continue;
            if (same(t, "SSDT")) search(t, f);
            if (same(t, "FACP") && rd32(t + 4) >= 44) { const u8* d = table(rd32(t + 40)); if (d && same(d, "DSDT")) search(d, f); }
        }
    }
    cat(out, n, max, "ACPI: "); cat_num(out, n, max, f.tables); cat(out, n, max, " device tables. I2C touchpad/keyboard entries: "); cat_num(out, n, max, f.hid_i2c);
    cat(out, n, max, ", I2C controllers: "); cat_num(out, n, max, pci_i2c + f.i2c_amd + f.i2c_intel);
    cat(out, n, max, f.i2c_amd ? " (AMD)" : pci_i2c ? " (PCI, likely Intel)" : "");
    cat(out, n, max, f.hid_i2c ? ". XIE has no I2C driver yet: use a USB mouse and keyboard.\n" : "\n");
    return n;
}
