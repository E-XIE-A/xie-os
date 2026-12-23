// gfx_install.cpp - the XIE installer. See gfx_install.h for the safety rules.
#include "gfx_install.h"
#include "gfx_ahci.h"
#include "gfx_nvme.h"
#include "gfx_usb.h"
#include "gfx_blk.h"

typedef unsigned char u8; typedef unsigned int u32;
static u8 g_a[512] __attribute__((aligned(64)));                // one sector
static u8 g_b[512] __attribute__((aligned(64)));                // a second one, for checking

static bool is_zero(const u8* b) { for (int i = 0; i < 512; i++) if (b[i]) return false; return true; }
static u32 rd32(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }

// read and write one sector of a target disk
static bool t_read(const InstDisk& d, u32 lba, void* buf) { return d.bus == 0 ? ahci_raw_read(d.idx, lba, buf) : nvme_raw_read(lba, buf); }
static bool t_write(const InstDisk& d, u32 lba, const void* buf) { return d.bus == 0 ? ahci_raw_write(d.idx, lba, buf) : nvme_raw_write(lba, buf); }

// How many sectors of the stick hold XIE: everything up to the end of its last partition.
unsigned int install_source_size() {
    if (blk_kind() != 3 || !usb_msc_present()) return 0;     // 3 = XIE started from a USB stick
    if (!usb_msc_read(0, g_a) || g_a[510] != 0x55 || g_a[511] != 0xAA) return 0;
    u32 end = 0; bool sys = false;
    for (int i = 0; i < 4; i++) {
        const u8* p = g_a + 446 + 16 * i;
        if (!p[4]) continue;
        if (p[4] == 0xDA) sys = true;
        u32 e = rd32(p + 8) + rd32(p + 12);
        if (e > end) end = e;
    }
    if (!sys || end > usb_msc_sectors()) return 0;
    return end;
}

// Looks at the first two sectors: all zero = blank. (Sector 1 holds the GPT header that Windows and Linux disks use.)
static int classify(const InstDisk& d, bool xie) {
    if (xie) return INST_XIE;
    if (!t_read(d, 0, g_a) || !t_read(d, 1, g_b)) return INST_NO;
    return (is_zero(g_a) && is_zero(g_b)) ? INST_BLANK : INST_OTHER;
}

int install_list(InstDisk* out, int max, unsigned int need) {
    int n = 0;
    for (int i = 0; i < ahci_disk_count() && n < max; i++) {
        InstDisk& d = out[n]; bool xie = false;
        if (!ahci_disk_info(i, &d.sectors, d.model, &xie)) continue;
        d.bus = 0; d.idx = i;
        d.state = ahci_disk_in_use(i) ? INST_NO : classify(d, xie);
        if (d.sectors < need) d.state = INST_NO;
        n++;
    }
    u32 bytes = 0; bool xie = false;
    if (n < max && nvme_disk_info(&out[n].sectors, &bytes, &xie)) {
        InstDisk& d = out[n];
        d.bus = 1; d.idx = 0;
        const char* m = "NVMe SSD"; int k = 0; for (; m[k]; k++) d.model[k] = m[k]; d.model[k] = 0;
        d.state = (bytes != 512 || blk_kind() == 5 || d.sectors < need) ? INST_NO : classify(d, xie);
        n++;
    }
    return n;
}

const char* install_why(const InstDisk& d, unsigned int need) {
    switch (d.state) {
        case INST_BLANK: return "empty: can be used";
        case INST_XIE:   return "holds XIE: can be used (the XIE on it is replaced)";
        case INST_OTHER: return "has other data (Windows, Linux or files): left alone";
    }
    if (d.bus == 0 && ahci_disk_in_use(d.idx)) return "XIE is running from it";
    if (d.bus == 1 && blk_kind() == 5) return "XIE is running from it";
    if (d.sectors < need) return "too small";
    u32 s = 0, b = 0; bool x = false;
    if (d.bus == 1 && nvme_disk_info(&s, &b, &x) && b != 512) return "uses 4096-byte sectors: a PC cannot start XIE from it yet";
    return "cannot be read";
}

const char* install_run(const InstDisk& d, void (*progress)(unsigned int, unsigned int)) {
    u32 total = install_source_size();
    if (!total) return "XIE did not start from a USB stick, so there is nothing to copy.";
    if (d.state != INST_BLANK && d.state != INST_XIE && d.state != INST_OTHER) return "This disk cannot be used.";
    if (d.sectors < total) return "The disk is too small.";
    if (d.bus == 0) ahci_install_unlock(d.idx); else nvme_install_unlock(true);
    const char* err = 0;
    // 1. Everything except sector 0, so a half-finished copy never looks like a working XIE disk.
    for (u32 s = 1; s < total && !err; s++) {
        if (!usb_msc_read(s, g_a)) { err = "Reading the USB stick failed."; break; }
        if (!t_write(d, s, g_a)) { err = "Writing the disk failed."; break; }
        if ((s & 4095) == 0 && progress) progress(s / 2, total);          // copying = the first half of the bar
    }
    // 2. The last 33 sectors of the disk: a Windows/Linux disk keeps a spare copy of its partition list there. Firmware that finds it
    //    could "repair" the disk back. (Only zeros are written, only on the disk that was chosen.)
    if (!err) {
        for (int i = 0; i < 512; i++) g_a[i] = 0;
        u32 s0 = d.sectors - 33; if (s0 < total) s0 = total;
        for (u32 s = s0; s < d.sectors; s++) if (!t_write(d, s, g_a)) { err = "Writing the end of the disk failed."; break; }
    }
    // 3. Check: the start area (boot files and the system partition) is compared completely, the rest every 64th sector.
    for (u32 s = 1; s < total && !err; s += (s < 131072 ? 1 : 64)) {
        if (!usb_msc_read(s, g_a) || !t_read(d, s, g_b)) { err = "Reading back for the check failed."; break; }
        for (int i = 0; i < 512; i++) if (g_a[i] != g_b[i]) { err = "The check found a difference: the disk did not store what was written."; break; }
        if ((s & 4095) == 0 && progress) progress(s / 2 + total / 2, total);
    }
    // 4. Sector 0 (the partition list) last.
    if (!err && (!usb_msc_read(0, g_a) || !t_write(d, 0, g_a) || !t_read(d, 0, g_b))) err = "Writing the partition list failed.";
    if (!err) for (int i = 0; i < 512; i++) if (g_a[i] != g_b[i]) { err = "The partition list did not check out."; break; }
    if (d.bus == 0) ahci_install_lock(); else nvme_install_unlock(false);
    if (!err && progress) progress(total, total);
    return err;
}
