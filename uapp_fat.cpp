// uapp_fat.cpp - the file system API of the kernel (gfx_fat.h) for a ring 3 app, built on the checked file system calls.
// The app never sees a real cluster number: a "folder" or "file" handle (FatEntry::cluster) is just a number that stands for a path.
// Every operation turns into one system call with the path, and the kernel decides (see gfx_uapp.cpp: no /System, no ".." ...).
#include "uapp_rt.h"
#include "gfx_fat.h"

static char hpath[256][128];
static int hcount = 0, hnext = 2;
static int slen_(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy_(char* d, const char* s, int max) { int i = 0; for (; i < max - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static bool seq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static unsigned int handle_of(const char* path) {          // handle 1 is always "/"
    if (hcount == 0) { hpath[1][0] = '/'; hpath[1][1] = 0; hcount = 2; }
    for (int i = 1; i < hcount; i++) if (seq(hpath[i], path)) return (unsigned int)i;
    int h;
    if (hcount < 256) h = hcount++; else { h = hnext++; if (hnext >= 256) hnext = 2; }
    scpy_(hpath[h], path, 128);
    return (unsigned int)h;
}
static const char* path_of(unsigned int h) { if (hcount == 0) handle_of("/"); return h < (unsigned)hcount ? hpath[h] : "/"; }
static void join(char* out, const char* dir, const char* name) {
    int n = 0; for (; dir[n] && n < 120; n++) out[n] = dir[n];
    if (n == 0 || out[n - 1] != '/') out[n++] = '/';
    for (int i = 0; name[i] && n < 127; i++) out[n++] = name[i];
    out[n] = 0;
}
static void parent_of(const char* path, char* out) { int n = slen_(path); while (n > 1 && path[n - 1] == '/') n--; int s = n; while (s > 0 && path[s - 1] != '/') s--; int pl = s > 1 ? s - 1 : 1; for (int i = 0; i < pl; i++) out[i] = path[i]; out[pl] = 0; }
static const char* name_of(const char* path) { int n = slen_(path), s = n; while (s > 0 && path[s - 1] != '/') s--; return path + s; }

bool fat_ok() { return u_drive_ok(); }
bool fat_mount() { return u_drive_ok(); }
unsigned int fat_root() { return handle_of("/"); }
const char* fat_label() { return u_drive_label(); }
unsigned int fat_free_kb() { return (unsigned int)u_drive_info(0); }
unsigned int fat_total_kb() { return (unsigned int)u_drive_info(1); }

int fat_list_range(unsigned int dir, int skip, FatEntry* out, int max) {
    static UaDirEnt ent[16];
    char base[128]; scpy_(base, path_of(dir), 128);
    int done = 0;
    while (done < max) {
        int want = max - done < 16 ? max - done : 16;
        int n = u_file_list(base, ent, want, skip + done);
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            FatEntry& e = out[done + i];
            scpy_(e.name, ent[i].name, 64); e.attr = (unsigned char)ent[i].attr; e.size = ent[i].size; e.date = (unsigned short)ent[i].date; e.time = (unsigned short)ent[i].time;
            char full[128]; join(full, base, e.name);
            e.cluster = handle_of(full); e.dir = dir; e.index = skip + done + i; e.lfn = 0;
        }
        done += n;
        if (n < want) break;
    }
    return done;
}
int fat_list(unsigned int dir, FatEntry* out, int max) { return fat_list_range(dir, 0, out, max); }
bool fat_resolve(const char* path, FatEntry* e) {
    char p[128]; scpy_(p, path, 128);
    if (p[0] != '/') return false;
    int n = slen_(p); while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    for (int i = 0; i < (int)sizeof(FatEntry); i++) ((char*)e)[i] = 0;
    if (n == 1) { e->name[0] = '/'; e->attr = FAT_DIR; e->cluster = fat_root(); return true; }
    int sz = u_file_size(p);
    if (sz == -1) return false;
    scpy_(e->name, name_of(p), 64);
    e->attr = sz == -2 ? FAT_DIR : 0; e->size = sz < 0 ? 0 : (unsigned int)sz;
    e->cluster = handle_of(p);
    char par[128]; parent_of(p, par); e->dir = handle_of(par);
    return true;
}
bool fat_find(unsigned int dir, const char* name, FatEntry* e) { char full[128]; join(full, path_of(dir), name); return fat_resolve(full, e); }
int fat_read(FatCursor*, unsigned int first, unsigned int size, unsigned int offset, void* dst, unsigned int n) {
    if (offset >= size) return 0;
    if (n > size - offset) n = size - offset;
    return u_file_read_at(path_of(first), dst, (int)n, (int)offset);
}
bool fat_read_file(const char* path, void* dst, unsigned int max, unsigned int* got) { int n = u_file_read(path, dst, (int)max); if (n < 0) return false; if (got) *got = (unsigned int)n; return true; }
bool fat_write_file(const char* path, const void* data, unsigned int n) { return u_file_write(path, data, (int)n); }
bool fat_mkdir(unsigned int dir, const char* name, unsigned int* nc) { char full[128]; join(full, path_of(dir), name); if (!u_mkdir(full)) return false; if (nc) *nc = handle_of(full); return true; }
bool fat_delete(const FatEntry* e) { return u_delete(path_of(e->cluster)); }
bool fat_rename(const FatEntry* e, const char* nn) {
    char old[128]; scpy_(old, path_of(e->cluster), 128);
    if (!u_rename(old, nn)) return false;
    char par[128], full[128]; parent_of(old, par); join(full, par, nn); scpy_(hpath[e->cluster], full, 128);   // the handle follows the file
    return true;
}
bool fat_move(const FatEntry* e, unsigned int nd) {
    char old[128]; scpy_(old, path_of(e->cluster), 128);
    if (!u_move(old, path_of(nd))) return false;
    char full[128]; join(full, path_of(nd), name_of(old)); scpy_(hpath[e->cluster], full, 128);
    return true;
}
bool fat_copy(const FatEntry* e, unsigned int dd, const char* nn) { char full[128]; join(full, path_of(dd), nn); return u_copy(path_of(e->cluster), full); }
void fat_stamp_now() {}
bool fat_name_valid(const char* name) {
    int n = slen_(name);
    if (n == 0 || n > 63) return false;
    if (name[0] == '.' && (n == 1 || (n == 2 && name[1] == '.'))) return false;
    if (name[n - 1] == ' ' || name[n - 1] == '.') return false;
    for (int i = 0; i < n; i++) { char c = name[i]; if (c < 32 || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false; }
    return true;
}
void fat_date_string(const FatEntry* e, char* out) {
    int d = e->date & 31, m = (e->date >> 5) & 15, y = 1980 + (e->date >> 9);
    if (e->date == 0) { out[0] = 0; return; }
    int n = 0;
    out[n++] = (char)('0' + m / 10); out[n++] = (char)('0' + m % 10); out[n++] = '/';
    out[n++] = (char)('0' + d / 10); out[n++] = (char)('0' + d % 10); out[n++] = '/';
    out[n++] = (char)('0' + y / 1000 % 10); out[n++] = (char)('0' + y / 100 % 10); out[n++] = (char)('0' + y / 10 % 10); out[n++] = (char)('0' + y % 10);
    out[n] = 0;
}
// writing a file piece by piece (Photo Lab's layered .xlp): the kernel keeps the open file, the app only says where each piece goes
bool fat_wopen(unsigned int dir, const char* name, FatWriter* w) { char full[128]; join(full, path_of(dir), name); w->size = 0; return u_wbegin(full); }
bool fat_wwrite(FatWriter* w, const void* data, unsigned int n) { w->size += n; return n == 0 ? true : u_wdata(data, n); }
bool fat_wclose(FatWriter*) { return u_wend(); }
bool fat_wpatch_first(FatWriter*, const void* sector512) { return u_wpatch(sector512); }
