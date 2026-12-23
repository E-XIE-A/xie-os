#pragma once
// SATA for XIE: an AHCI driver (the normal way a PC talks to its SATA disks and SSDs), polled, one sector at a time.
// SAFETY: XIE only ever WRITES to a SATA disk that already carries an XIE system partition (MBR type 0xDA).
// Every other disk is only listed (`hwinfo`) and never touched, so Windows or Linux disks are safe.
bool ahci_init();                              // finds the controller and the disks behind it
bool ahci_present();                           // a controller was found
bool ahci_sys_present();                       // a disk with an XIE system partition was found
bool ahci_sys_read(unsigned int lba, void* buf);         // sector lba of the XIE system partition
bool ahci_sys_write(unsigned int lba, const void* buf);
unsigned int ahci_data_start();                // first sector of the FAT32 data partition on that disk (0 = none)
bool ahci_data_read(unsigned int lba, void* buf);        // lba 0 = first sector of the data partition
bool ahci_data_write(unsigned int lba, const void* buf);
int  ahci_report(char* out, int max);          // text for `hwinfo`
// For the installer only. Writing works only on the one disk the installer unlocked after the user confirmed it.
int  ahci_disk_count();
bool ahci_disk_info(int i, unsigned int* sectors, char* model41, bool* is_xie);
bool ahci_disk_in_use(int i);                  // XIE uses this disk right now
bool ahci_raw_read(int i, unsigned int lba, void* buf);
bool ahci_raw_write(int i, unsigned int lba, const void* buf);
void ahci_install_unlock(int i);
void ahci_install_lock();
bool ahci_xie_read(unsigned int lba, void* buf);          // whole XIE disk (for drive encryption); refuses if there is none
bool ahci_xie_write(unsigned int lba, const void* buf);
