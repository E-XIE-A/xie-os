// XIE block device: the data drive (second QEMU data disk = secondary IDE master). Sectors are 512 bytes.
#ifndef GFX_BLK_H
#define GFX_BLK_H
bool blk_present();                                         // a drive answered
bool blk_read(unsigned int lba, void* buf);                 // reads one sector into buf (2-byte aligned)
bool blk_write(unsigned int lba, const void* buf);          // writes one sector
bool blk_raw_read(unsigned int lba, void* buf);             // the same without any encryption layer (gfx_vol.cpp uses these)
bool blk_raw_write(unsigned int lba, const void* buf);
unsigned int blk_data_start();                               // where the data partition starts on its disk (0 for the IDE data drive)
bool blk_disk_read(unsigned int lba, void* buf);             // the whole disk (sector 0 = partition list): only for drive encryption
bool blk_disk_write(unsigned int lba, const void* buf);
int  blk_kind();                                            // 0 none, 1 IDE data drive, 2 the BIOS boot disk (USB stick / hard disk)
#endif
