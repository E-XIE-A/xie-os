// XIE block device: the data drive (second QEMU data disk = secondary IDE master). Sectors are 512 bytes.
#ifndef GFX_BLK_H
#define GFX_BLK_H
bool blk_present();                                         // a drive answered
bool blk_read(unsigned int lba, void* buf);                 // reads one sector into buf (2-byte aligned)
bool blk_write(unsigned int lba, const void* buf);          // writes one sector
int  blk_kind();                                            // 0 none, 1 IDE data drive, 2 the BIOS boot disk (USB stick / hard disk)
#endif
