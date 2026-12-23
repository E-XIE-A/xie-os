#pragma once
// The XIE installer: copies the USB stick XIE is running from onto an internal SATA or NVMe disk, so the PC can start without the stick.
// SAFETY RULES
//  * Only a BLANK disk (nothing written at its start) or a disk that already holds XIE can be chosen normally.
//  * A disk with anything else on it (Windows, Linux, files) is refused unless the user asks for it on purpose AND confirms twice.
//  * The disk XIE is using right now, and SSDs with 4096-byte sectors (a PC could not start from them), are never offered.
//  * The disk drivers refuse every write unless the installer unlocked exactly that one disk, just for the copy.
struct InstDisk {
    int bus;                 // 0 SATA, 1 NVMe
    int idx;                 // which SATA disk (NVMe: always 0)
    unsigned int sectors;    // size in 512-byte sectors
    char model[41];
    int state;               // INST_* below
};
enum { INST_BLANK = 0, INST_XIE = 1, INST_OTHER = 2, INST_NO = 3 };
int  install_list(InstDisk* out, int max, unsigned int need);   // the internal disks; need = sectors the copy needs (too small -> INST_NO)
const char* install_why(const InstDisk& d, unsigned int need);  // one line: what is on the disk / why it cannot be used
unsigned int install_source_size();                            // sectors to copy from the stick (0 = XIE did not start from a stick)
// Does the copy. progress(done, total) is called now and then. Returns 0 if everything was written and checked, otherwise a message.
const char* install_run(const InstDisk& d, void (*progress)(unsigned int done, unsigned int total));
