// Data drive access. Two ways, chosen at start-up:
//   1) BIOS: the disk XIE was booted from (a USB stick or hard disk) when it has a FAT32 partition. The kernel calls the BIOS
//      (int 13h) through a small real-mode thunk (rm_thunk.asm), so any disk the BIOS can boot from works.
//   2) IDE (ATA) in PIO mode on the secondary channel, master drive (ports 0x170..0x177, control 0x376): the extra QEMU drive.
#include "gfx.h"
#include "gfx_blk.h"
#include "gfx_vol.h"
#include "gfx_usb.h"
#include "gfx_ahci.h"
#include "gfx_nvme.h"

static inline unsigned char inb(unsigned short port) { unsigned char v; asm volatile ("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outb(unsigned short port, unsigned char v) { asm volatile ("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline unsigned short inw(unsigned short port) { unsigned short v; asm volatile ("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outw(unsigned short port, unsigned short v) { asm volatile ("outw %0, %1" : : "a"(v), "Nd"(port)); }

#define IDE_DATA 0x170
#define IDE_SECT 0x172
#define IDE_LBA0 0x173
#define IDE_LBA1 0x174
#define IDE_LBA2 0x175
#define IDE_DRV  0x176
#define IDE_CMD  0x177          // status when read
#define IDE_CTRL 0x376

static bool wait_not_busy() {
    for (int i = 0; i < 300000; i++) {
        unsigned char s = inb(IDE_CMD);
        if (s == 0xFF) return false;                 // no drive on the channel
        if (!(s & 0x80)) return true;
    }
    return false;
}

static bool select_and_set(unsigned int lba) {
    if (!wait_not_busy()) return false;
    outb(IDE_DRV, 0xE0 | ((lba >> 24) & 0x0F));      // master, LBA mode
    for (int i = 0; i < 4; i++) inb(IDE_CTRL);
    if (!wait_not_busy()) return false;
    outb(IDE_SECT, 1);
    outb(IDE_LBA0, lba & 0xFF);
    outb(IDE_LBA1, (lba >> 8) & 0xFF);
    outb(IDE_LBA2, (lba >> 16) & 0xFF);
    return true;
}

static bool wait_drq() {
    for (int i = 0; i < 300000; i++) {
        unsigned char s = inb(IDE_CMD);
        if (s & 0x01) return false;                  // error
        if (!(s & 0x80) && (s & 0x08)) return true;
    }
    return false;
}

static bool ide_present() {
    static int state = -1;
    if (state < 0) {
        outb(IDE_DRV, 0xE0);
        for (int i = 0; i < 4; i++) inb(IDE_CTRL);
        unsigned char s = inb(IDE_CMD);
        state = (s != 0 && s != 0xFF) ? 1 : 0;
    }
    return state == 1;
}

static bool ide_read(unsigned int lba, void* buf) {
    if (!select_and_set(lba)) return false;
    outb(IDE_CMD, 0x20);                             // READ SECTORS
    if (!wait_drq()) return false;
    unsigned short* w = (unsigned short*)buf;
    for (int k = 0; k < 256; k++) w[k] = inw(IDE_DATA);
    return true;
}

static bool ide_write(unsigned int lba, const void* buf) {
    if (!select_and_set(lba)) return false;
    outb(IDE_CMD, 0x30);                             // WRITE SECTORS
    if (!wait_drq()) return false;
    const unsigned short* w = (const unsigned short*)buf;
    for (int k = 0; k < 256; k++) outw(IDE_DATA, w[k]);
    outb(IDE_CMD, 0xE7);                             // FLUSH CACHE
    return wait_not_busy();
}

// ======================= BIOS disk (the drive we booted from) =======================
#define THUNK ((void (*)())0x7000)
#define BOUNCE ((unsigned char*)0x1000)                 // 16 KB below the thunk: the BIOS reads/writes here
#define BOUNCE_SECT 32
static bool bios_io(bool write, unsigned int lba, unsigned int count) {      // count <= 32, data in BOUNCE
    volatile unsigned char* dap = (volatile unsigned char*)0x5F20;
    for (int i = 0; i < 16; i++) dap[i] = 0;
    dap[0] = 16;
    *(volatile unsigned short*)(dap + 2) = (unsigned short)count;
    *(volatile unsigned short*)(dap + 4) = 0;           // offset
    *(volatile unsigned short*)(dap + 6) = 0x0100;      // segment: 0x0100:0000 = linear 0x1000
    *(volatile unsigned int*)(dap + 8) = lba;
    *(volatile unsigned int*)0x5F30 = write ? 0x43 : 0x42;
    *(volatile unsigned int*)0x5F34 = *(volatile unsigned char*)0x5F10;
    *(volatile unsigned int*)0x5F38 = 0xFF;
    *(volatile unsigned int*)0x5F3C = 1;
    THUNK();
    return *(volatile unsigned int*)0x5F3C == 0 && (*(volatile unsigned int*)0x5F38 & 0xFF) == 0;
}
static unsigned char bios_cache[BOUNCE_SECT * 512];
static unsigned int bios_cache_lba = 0xFFFFFFFF;        // first sector held in the cache
static bool bios_read(unsigned int lba, void* buf) {
    unsigned int base = lba & ~(unsigned)(BOUNCE_SECT - 1);
    if (bios_cache_lba != base) {
        bios_cache_lba = 0xFFFFFFFF;
        if (bios_io(false, base, BOUNCE_SECT)) {
            for (int i = 0; i < BOUNCE_SECT * 512; i++) bios_cache[i] = BOUNCE[i];
            bios_cache_lba = base;
        } else {                                        // near the end of the disk (or a BIOS that dislikes big reads): one sector
            if (!bios_io(false, lba, 1)) return false;
            unsigned char* d = (unsigned char*)buf;
            for (int i = 0; i < 512; i++) d[i] = BOUNCE[i];
            return true;
        }
    }
    const unsigned char* s = bios_cache + (lba - base) * 512;
    unsigned char* d = (unsigned char*)buf;
    for (int i = 0; i < 512; i++) d[i] = s[i];
    return true;
}
static bool bios_write(unsigned int lba, const void* buf) {
    const unsigned char* s = (const unsigned char*)buf;
    for (int i = 0; i < 512; i++) BOUNCE[i] = s[i];
    if (!bios_io(true, lba, 1)) return false;
    if (bios_cache_lba != 0xFFFFFFFF && lba >= bios_cache_lba && lba < bios_cache_lba + BOUNCE_SECT)
        for (int i = 0; i < 512; i++) bios_cache[(lba - bios_cache_lba) * 512 + i] = s[i];
    return true;
}
static bool bios_has_fat() {
#ifdef __x86_64__
    return false;                                       // the 64-bit kernel cannot call the BIOS: it uses its own ATA driver
#endif                            // does the boot disk have a FAT32 partition in its partition table?
    if (usb_present()) return false;                    // XIE drives the USB controller itself now: one BIOS call would let the BIOS write its old
                                                        // addresses into the controller and stop every USB device. XIE's own disk drivers do the work instead.
    if (*(volatile unsigned int*)0x5F14 != 0x544F4F42 || *(volatile unsigned char*)0x5F10 < 0x80) return false;
    static unsigned char s[512];
    if (!bios_read(0, s) || s[510] != 0x55 || s[511] != 0xAA) return false;
    for (int e = 0; e < 4; e++) { unsigned char t = s[446 + e * 16 + 4]; if (t == 0x0B || t == 0x0C) return true; }
    return false;
}

// ======================= the public functions: pick BIOS or IDE =======================
static int g_mode = -1;                                 // 0 none, 1 IDE, 2 BIOS
static void pick() {
    if (g_mode >= 0) return;
    if (bios_has_fat()) g_mode = 2;
    else if (usb_msc_present() && usb_data_start()) g_mode = 3;
    else if (nvme_data_start()) g_mode = 5;                 // 5 = the FAT32 data partition on an XIE NVMe SSD
    else if (ahci_data_start()) g_mode = 4;                 // 4 = the FAT32 data partition on an XIE SATA disk (LBA 0 = its first sector)
    else g_mode = ide_present() ? 1 : 0;      // 3 = the FAT32 partition on the USB stick XIE runs from (LBA 0 = its first sector, like a bare volume)
}
bool blk_present() { pick(); return g_mode != 0; }
int  blk_kind() { pick(); return g_mode; }
bool blk_raw_read(unsigned int lba, void* buf) { pick(); if (g_mode == 3) return usb_msc_read(usb_data_start() + lba, buf); if (g_mode == 4) return ahci_data_read(lba, buf); if (g_mode == 5) return nvme_data_read(lba, buf); return g_mode == 2 ? bios_read(lba, buf) : (g_mode == 1 ? ide_read(lba, buf) : false); }
bool blk_raw_write(unsigned int lba, const void* buf) { pick(); if (g_mode == 3) return usb_msc_write(usb_data_start() + lba, buf); if (g_mode == 4) return ahci_data_write(lba, buf); if (g_mode == 5) return nvme_data_write(lba, buf); return g_mode == 2 ? bios_write(lba, buf) : (g_mode == 1 ? ide_write(lba, buf) : false); }
// the normal way in: an encrypted data drive is decrypted / encrypted on the way (gfx_vol.cpp); a plain one passes straight through
// Where the data partition starts on its disk (modes 3, 4, 5); 0 when lba 0 of the block layer already is the disk's sector 0 (mode 1).
unsigned int blk_data_start() { pick(); return g_mode == 3 ? usb_data_start() : g_mode == 4 ? ahci_data_start() : g_mode == 5 ? nvme_data_start() : 0; }
// The whole disk the data lives on, sector 0 = its partition list (drive encryption needs that and the header before the partition).
bool blk_disk_read(unsigned int lba, void* buf) { pick(); if (g_mode == 3) return usb_msc_read(lba, buf); if (g_mode == 4) return ahci_xie_read(lba, buf); if (g_mode == 5) return nvme_raw_read(lba, buf); return blk_raw_read(lba, buf); }
bool blk_disk_write(unsigned int lba, const void* buf) { pick(); if (g_mode == 3) return usb_msc_write(lba, buf); if (g_mode == 4) return ahci_xie_write(lba, buf); if (g_mode == 5) return nvme_xie_write(lba, buf); return blk_raw_write(lba, buf); }
static bool enc_mode() { return g_mode == 1 || g_mode >= 3; }
bool blk_read(unsigned int lba, void* buf) { pick(); if (enc_mode() && vol_active()) return vol_read(blk_data_start() + lba, buf); return blk_raw_read(lba, buf); }
bool blk_write(unsigned int lba, const void* buf) { pick(); if (enc_mode() && vol_active()) return vol_write(blk_data_start() + lba, buf); return blk_raw_write(lba, buf); }
