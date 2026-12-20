// XIE FAT32 file system (the data drive). Reads and writes the same format Windows uses, including long file names.
#ifndef GFX_FAT_H
#define GFX_FAT_H

struct FatEntry {
    char name[64];                 // long name (cut to 63 characters)
    unsigned char attr;            // 0x10 = folder
    unsigned int size, cluster;    // size in bytes (0 for folders), first cluster
    unsigned int dir;              // first cluster of the folder this entry is in
    int index, lfn;                // where its short entry sits in that folder, and how many long-name entries come before it
    unsigned short date, time;     // FAT date / time (see fat_date_string)
};
#define FAT_DIR 0x10

bool fat_mount();                                        // call once; false if there is no usable FAT32 drive
bool fat_ok();
unsigned int fat_root();                                 // first cluster of the root folder
const char* fat_label();
unsigned int fat_free_kb();                              // free space in KB (scans the FAT: not instant)
unsigned int fat_total_kb();

int  fat_list(unsigned int dir, FatEntry* out, int max); // entries of a folder (without . and ..), returns how many
int  fat_list_range(unsigned int dir, int skip, FatEntry* out, int max);   // the same, starting after "skip" entries
bool fat_find(unsigned int dir, const char* name, FatEntry* out);
bool fat_resolve(const char* path, FatEntry* out);       // "/Music/song.wav"; "/" gives the root folder

// reading: a cursor remembers where the last read ended, so reading forward is fast
struct FatCursor { unsigned int first, idx, cur; };
int  fat_read(FatCursor* c, unsigned int first, unsigned int size, unsigned int offset, void* dst, unsigned int n);

// writing a new file (an existing file with the same name is replaced)
struct FatWriter { unsigned int dir, first, cur, size; int sec, fill; char name[64]; unsigned char buf[512]; };
bool fat_wopen(unsigned int dir, const char* name, FatWriter* w);
bool fat_wwrite(FatWriter* w, const void* data, unsigned int n);
bool fat_wclose(FatWriter* w);
bool fat_wpatch_first(FatWriter* w, const void* sector512);   // after fat_wclose: overwrites the first 512 bytes of the file (headers that are only known at the end)

bool fat_mkdir(unsigned int dir, const char* name, unsigned int* new_cluster);
bool fat_delete(const FatEntry* e);                      // folders are deleted with everything inside
bool fat_rename(const FatEntry* e, const char* new_name);
bool fat_move(const FatEntry* e, unsigned int new_dir);  // same drive: no data is copied
bool fat_copy(const FatEntry* e, unsigned int dst_dir, const char* new_name);   // files and folders

// whole-file helpers (small files)
bool fat_read_file(const char* path, void* dst, unsigned int max, unsigned int* got);
bool fat_write_file(const char* path, const void* data, unsigned int n);        // the folder must exist

void fat_date_string(const FatEntry* e, char* out);      // "12/16/2026"
bool fat_name_valid(const char* name);
extern "C" void fat_set_stamp(unsigned short date, unsigned short time);   // date/time given to new files
void fat_stamp_now();                                    // set from the clock (gfx_shell.cpp)

#endif
