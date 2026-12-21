#pragma once
// NVMe for XIE: the driver for the SSDs inside most modern laptops. Polled, one queue, one sector per command.
// SAFETY: same rule as SATA: XIE only WRITES to an NVMe disk that already carries an XIE system partition (MBR type 0xDA).
// Other disks are only listed by `hwinfo` and never touched. Only 512-byte-sector disks are supported for now.
bool nvme_init();
bool nvme_present();
bool nvme_sys_present();
bool nvme_sys_read(unsigned int lba, void* buf);
bool nvme_sys_write(unsigned int lba, const void* buf);
unsigned int nvme_data_start();                // first sector of the FAT32 data partition (0 = none)
bool nvme_data_read(unsigned int lba, void* buf);        // lba 0 = first sector of the data partition
bool nvme_data_write(unsigned int lba, const void* buf);
int  nvme_report(char* out, int max);
