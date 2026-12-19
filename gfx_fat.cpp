// XIE FAT32 driver. Layout of the volume (all numbers in sectors of 512 bytes):
//   [partition start] boot sector | reserved | FAT #1 | FAT #2 | data area (cluster 2 comes first; a cluster is "spc" sectors)
// The FAT is a table with one 32-bit number per cluster: 0 = free, 0x0FFFFFF8+ = end of file, anything else = the next cluster.
// A folder is a file full of 32-byte entries. A long name is stored in extra entries (13 letters each) just before the short one.
#include "gfx.h"
#include "gfx_blk.h"
#include "gfx_fat.h"

static bool g_ok = false;
static unsigned int part, spc, reserved, nfats, fatsz, root, clusters, total_sectors;
static unsigned int fat_lba, data_lba;
static char g_label[12];

static unsigned char fbuf[512];
static unsigned int flba = 0xFFFFFFFF;
static bool fdirty = false;
static unsigned int hint = 2;
static unsigned int fsinfo_sec = 0;       // sector of FSInfo (the free-space hint); we mark it "unknown" on the first change
static bool fsinfo_done = false;

static bool fat_flush() {
    if (!fdirty) return true;
    if (!fsinfo_done && fsinfo_sec) {
        static unsigned char fi[512];
        fsinfo_done = true;
        if (blk_read(part + fsinfo_sec, fi) && fi[0] == 'R' && fi[1] == 'R' && fi[2] == 'a' && fi[3] == 'A') {
            *(unsigned int*)(fi + 488) = 0xFFFFFFFF; *(unsigned int*)(fi + 492) = 0xFFFFFFFF;       // 0xFFFFFFFF = "not known": readers count for themselves
            blk_write(part + fsinfo_sec, fi);
        }
    }
    for (unsigned int i = 0; i < nfats; i++) if (!blk_write(flba + i * fatsz, fbuf)) return false;
    fdirty = false;
    return true;
}
static bool fat_load(unsigned int lba) {
    if (flba == lba) return true;
    if (!fat_flush()) return false;
    if (!blk_read(lba, fbuf)) return false;
    flba = lba;
    return true;
}
static unsigned int fat_get(unsigned int c) {
    if (!fat_load(fat_lba + c / 128)) return 0x0FFFFFFF;
    return (*(unsigned int*)(fbuf + (c % 128) * 4)) & 0x0FFFFFFF;
}
static void fat_set(unsigned int c, unsigned int v) {
    if (!fat_load(fat_lba + c / 128)) return;
    unsigned int* p = (unsigned int*)(fbuf + (c % 128) * 4);
    *p = (*p & 0xF0000000) | (v & 0x0FFFFFFF);
    fdirty = true;
}
static inline bool is_valid(unsigned int c) { return c >= 2 && c < clusters + 2; }
static inline unsigned int clba(unsigned int c) { return data_lba + (c - 2) * spc; }

static unsigned int alloc_cluster() {
    for (unsigned int n = 0; n < clusters; n++) {
        unsigned int c = hint + n;
        if (c >= clusters + 2) c -= clusters;
        if (fat_get(c) == 0) { fat_set(c, 0x0FFFFFFF); hint = c + 1; return c; }
    }
    return 0;
}
static void free_chain(unsigned int c) {
    while (is_valid(c)) { unsigned int nx = fat_get(c); fat_set(c, 0); if (c < hint) hint = c; c = nx; }
}

// ---- small string helpers ----
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static bool eq_nocase(const char* a, const char* b) { while (*a && up(*a) == up(*b)) { a++; b++; } return *a == 0 && *b == 0; }

// ---- mount ----
bool fat_ok() { return g_ok; }
unsigned int fat_root() { return root; }
const char* fat_label() { return g_label; }

bool fat_mount() {
    g_ok = false;
    if (!blk_present()) return false;
    static unsigned char s[512];
    if (!blk_read(0, s)) return false;
    part = 0;
    bool bpb = (s[11] | (s[12] << 8)) == 512 && s[82] == 'F' && s[83] == 'A' && s[84] == 'T';
    if (!bpb) {                                                // not a bare FAT volume: look at the partition table
        if (s[510] != 0x55 || s[511] != 0xAA) return false;
        unsigned char type = s[446 + 4];
        if (type != 0x0B && type != 0x0C) return false;
        part = *(unsigned int*)(s + 446 + 8);
        if (!blk_read(part, s)) return false;
    }
    if ((s[11] | (s[12] << 8)) != 512 || s[510] != 0x55 || s[511] != 0xAA) return false;
    spc = s[13]; reserved = s[14] | (s[15] << 8); nfats = s[16];
    total_sectors = *(unsigned int*)(s + 32);
    fatsz = *(unsigned int*)(s + 36);
    root = *(unsigned int*)(s + 44);
    if (spc == 0 || nfats == 0 || fatsz == 0 || (s[17] | (s[18] << 8)) != 0) return false;     // root entries must be 0 on FAT32
    // A damaged or hostile volume must not make us loop for hours or read outside the FAT: check that the numbers agree (32-bit only, no 64-bit divide in the kernel).
    {
        if (reserved == 0 || nfats == 0 || nfats > 4 || spc == 0 || (spc & (spc - 1)) != 0 || spc > 128 || fatsz == 0 || fatsz > 0x800000u) return false;
        unsigned int meta = reserved + nfats * fatsz;
        if (meta < reserved || total_sectors <= meta) return false;
        unsigned int cl = (total_sectors - meta) / spc;
        if (cl < 1 || cl > 0x0FFFFFF0u || fatsz * 128 < cl + 2 || root < 2 || root >= cl + 2) return false;
    }
    fat_lba = part + reserved;
    data_lba = fat_lba + nfats * fatsz;
    clusters = (total_sectors - reserved - nfats * fatsz) / spc;
    for (int i = 0; i < 11; i++) g_label[i] = (char)s[71 + i];
    g_label[11] = 0;
    for (int i = 10; i >= 0 && g_label[i] == ' '; i--) g_label[i] = 0;
    fsinfo_sec = s[48] | (s[49] << 8); fsinfo_done = false;
    flba = 0xFFFFFFFF; fdirty = false; hint = 2;
    g_ok = true;
    return true;
}

unsigned int fat_total_kb() { return g_ok ? clusters * spc / 2 : 0; }
unsigned int fat_free_kb() {
    if (!g_ok) return 0;
    unsigned int free_c = 0;
    for (unsigned int c = 2; c < clusters + 2; c++) if (fat_get(c) == 0) free_c++;
    return free_c * spc / 2;
}

// ---- directory scanning ----
struct DirScan {
    unsigned int dir, cluster;
    int sec, ent, idx;
    bool loaded, eof;
    unsigned char buf[512];
    char lfn[256]; int nl; unsigned char cks;
};
static void scan_begin(DirScan* d, unsigned int dir) {
    d->dir = dir; d->cluster = dir; d->sec = 0; d->ent = 0; d->idx = 0; d->loaded = false; d->eof = !is_valid(dir); d->nl = 0;
}
static unsigned char lfn_sum(const unsigned char* n11) {
    unsigned char s = 0;
    for (int i = 0; i < 11; i++) s = (unsigned char)(((s & 1) << 7) + (s >> 1) + n11[i]);
    return s;
}
// returns the next real entry (skipping deleted ones, ".", ".." and the volume label)
static bool scan_next(DirScan* d, FatEntry* out) {
    while (!d->eof) {
        if (!d->loaded) {
            if (!blk_read(clba(d->cluster) + d->sec, d->buf)) { d->eof = true; return false; }
            d->loaded = true;
        }
        const unsigned char* e = d->buf + d->ent * 32;
        int my_idx = d->idx;
        bool found = false;
        if (e[0] == 0) { d->eof = true; return false; }
        if (e[0] == 0xE5) d->nl = 0;
        else if (e[11] == 0x0F) {                                   // a piece of a long name
            int seq = e[0] & 0x1F;
            if (e[0] & 0x40) { d->nl = 0; for (int i = 0; i < 256; i++) d->lfn[i] = 0; d->cks = e[13]; }
            if (seq >= 1 && seq <= 19) {
                static const unsigned char pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
                for (int k = 0; k < 13; k++) {
                    unsigned int lo = e[pos[k]], hi = e[pos[k] + 1];
                    int at = (seq - 1) * 13 + k;
                    if (at < 255) d->lfn[at] = (hi == 0 && lo != 0xFF) ? (char)lo : (lo == 0 && hi == 0 ? 0 : (hi == 0xFF ? 0 : '?'));
                }
                d->nl++;
            }
        } else if (e[11] & 0x08) d->nl = 0;                         // volume label
        else if (e[0] == '.' && (e[1] == ' ' || (e[1] == '.' && e[2] == ' '))) d->nl = 0;
        else {
            FatEntry* o = out;
            int n = 0;
            if (d->nl > 0 && lfn_sum(e) == d->cks) {
                for (; n < 63 && d->lfn[n]; n++) o->name[n] = d->lfn[n];
            } else {
                bool lb = e[12] & 0x08, le = e[12] & 0x10;
                for (int i = 0; i < 8 && e[i] != ' '; i++) o->name[n++] = (lb && e[i] >= 'A' && e[i] <= 'Z') ? (char)(e[i] + 32) : (char)e[i];
                if (e[8] != ' ') {
                    o->name[n++] = '.';
                    for (int i = 8; i < 11 && e[i] != ' '; i++) o->name[n++] = (le && e[i] >= 'A' && e[i] <= 'Z') ? (char)(e[i] + 32) : (char)e[i];
                }
            }
            o->name[n] = 0;
            o->attr = e[11];
            o->cluster = ((unsigned int)(e[20] | (e[21] << 8)) << 16) | (e[26] | (e[27] << 8));
            o->size = *(const unsigned int*)(e + 28);
            o->time = (unsigned short)(e[22] | (e[23] << 8)); o->date = (unsigned short)(e[24] | (e[25] << 8));
            o->dir = d->dir; o->index = my_idx; o->lfn = (d->nl > 0 && lfn_sum(e) == d->cks) ? d->nl : 0;
            d->nl = 0;
            found = true;
        }
        // advance to the next raw entry
        d->ent++; d->idx++;
        if (d->ent == 16) {
            d->ent = 0; d->sec++; d->loaded = false;
            if ((unsigned)d->sec == spc) {
                d->sec = 0;
                d->cluster = fat_get(d->cluster);
                if (!is_valid(d->cluster)) d->eof = true;
            }
        }
        if (found) return true;
    }
    return false;
}

int fat_list_range(unsigned int dir, int skip, FatEntry* out, int max) {
    if (!g_ok) return 0;
    static DirScan d;                                   // (static: too big for comfort on the stack, and listing is not re-entrant)
    scan_begin(&d, dir);
    FatEntry skipped;
    for (int i = 0; i < skip; i++) if (!scan_next(&d, &skipped)) return 0;
    int n = 0;
    while (n < max && scan_next(&d, &out[n])) n++;
    return n;
}
int fat_list(unsigned int dir, FatEntry* out, int max) { return fat_list_range(dir, 0, out, max); }
bool fat_find(unsigned int dir, const char* name, FatEntry* out) {
    if (!g_ok) return false;
    static DirScan d;
    scan_begin(&d, dir);
    while (scan_next(&d, out)) if (eq_nocase(out->name, name)) return true;
    return false;
}
bool fat_resolve(const char* path, FatEntry* out) {
    if (!g_ok) return false;
    unsigned int dir = root;
    out->name[0] = '/'; out->name[1] = 0; out->attr = FAT_DIR; out->cluster = root; out->size = 0; out->dir = 0; out->index = -1; out->lfn = 0;
    char part_name[64];
    const char* p = path;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        int n = 0;
        while (*p && *p != '/' && n < 63) part_name[n++] = *p++;
        part_name[n] = 0;
        if (!(out->attr & FAT_DIR)) return false;
        if (!fat_find(dir, part_name, out)) return false;
        dir = out->cluster;
    }
    return true;
}

// ---- reading ----
int fat_read(FatCursor* cur, unsigned int first, unsigned int size, unsigned int offset, void* dst, unsigned int n) {
    if (!g_ok || offset >= size) return 0;
    if (n > size - offset) n = size - offset;
    unsigned int csz = spc * 512;
    unsigned int want = offset / csz;
    if (cur->first != first || want < cur->idx || cur->cur == 0) { cur->first = first; cur->idx = 0; cur->cur = first; }
    while (cur->idx < want) { cur->cur = fat_get(cur->cur); cur->idx++; if (!is_valid(cur->cur)) { cur->cur = 0; return 0; } }
    unsigned char* out = (unsigned char*)dst;
    unsigned int done = 0;
    static unsigned char sb[512];
    while (done < n) {
        unsigned int off = offset + done;
        unsigned int cidx = off / csz;
        if (cidx != cur->idx) {
            cur->cur = fat_get(cur->cur); cur->idx++;
            if (!is_valid(cur->cur)) { cur->cur = 0; break; }
        }
        unsigned int in_c = off % csz, sec = in_c / 512, in_s = in_c % 512;
        unsigned int take = 512 - in_s;
        if (take > n - done) take = n - done;
        if (in_s == 0 && take == 512) {
            if (!blk_read(clba(cur->cur) + sec, out + done)) break;
        } else {
            if (!blk_read(clba(cur->cur) + sec, sb)) break;
            for (unsigned int i = 0; i < take; i++) out[done + i] = sb[in_s + i];
        }
        done += take;
    }
    return (int)done;
}

// ---- folder entry writing ----
static bool dir_loc(unsigned int dir, int idx, unsigned int* lba, unsigned int* off, bool extend) {
    unsigned int per_cluster = spc * 16;
    unsigned int steps = (unsigned)idx / per_cluster, c = dir;
    for (unsigned int i = 0; i < steps; i++) {
        unsigned int nx = fat_get(c);
        if (!is_valid(nx)) {
            if (!extend) return false;
            nx = alloc_cluster();
            if (!nx) return false;
            fat_set(c, nx);
            static unsigned char z[512];
            for (int k = 0; k < 512; k++) z[k] = 0;
            for (unsigned int s = 0; s < spc; s++) blk_write(clba(nx) + s, z);
        }
        c = nx;
    }
    unsigned int in_c = (unsigned)idx % per_cluster;
    *lba = clba(c) + in_c / 16;
    *off = (in_c % 16) * 32;
    return true;
}
static bool dir_get(unsigned int dir, int idx, unsigned char* e32) {
    unsigned int lba, off; static unsigned char s[512];
    if (!dir_loc(dir, idx, &lba, &off, false)) return false;
    if (!blk_read(lba, s)) return false;
    for (int i = 0; i < 32; i++) e32[i] = s[off + i];
    return true;
}
static bool dir_put(unsigned int dir, int idx, const unsigned char* e32) {
    unsigned int lba, off; static unsigned char s[512];
    if (!dir_loc(dir, idx, &lba, &off, true)) return false;
    if (!blk_read(lba, s)) return false;
    for (int i = 0; i < 32; i++) s[off + i] = e32[i];
    return blk_write(lba, s);
}

bool fat_name_valid(const char* name) {
    int n = slen(name);
    if (n == 0 || n > 63) return false;
    if (name[0] == '.' && (n == 1 || (n == 2 && name[1] == '.'))) return false;
    if (name[n - 1] == ' ' || name[n - 1] == '.') return false;
    for (int i = 0; i < n; i++) { char c = name[i]; if (c < 32 || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false; }
    return true;
}

static unsigned int g_stamp_date = (46 << 9) | (12 << 5) | 16, g_stamp_time = 0;     // 2026-12-16 until the clock is read
extern "C" void fat_set_stamp(unsigned short date, unsigned short time) { g_stamp_date = date; g_stamp_time = time; }

// creates the entries (long name + short name) of a new file or folder in dir
static bool dir_add(unsigned int dir, const char* name, unsigned char attr, unsigned int cluster, unsigned int size) {
    fat_stamp_now();
    int nlen = slen(name);
    // --- short name
    char base[9], ext[4]; int bl = 0, el = 0;
    int dot = -1;
    for (int i = nlen - 1; i > 0; i--) if (name[i] == '.') { dot = i; break; }
    bool plain = true;                                             // fits 8.3 exactly (and is already upper case): no long name needed
    for (int i = 0; i < (dot < 0 ? nlen : dot); i++) {
        char c = name[i];
        if (c == ' ' || c == '.') { plain = false; continue; }
        if (c >= 'a' && c <= 'z') plain = false;
        if (bl < 8) base[bl++] = up(c); else plain = false;
    }
    if (dot >= 0) for (int i = dot + 1; i < nlen; i++) {
        char c = name[i];
        if (c == ' ') { plain = false; continue; }
        if (c >= 'a' && c <= 'z') plain = false;
        if (el < 3) ext[el++] = up(c); else plain = false;
    }
    for (int i = 0; i < nlen; i++) { char c = name[i]; if (c == '+' || c == ',' || c == ';' || c == '=' || c == '[' || c == ']') plain = false; }
    unsigned char sn[11];
    int tail = 0;
    FatEntry probe;
    while (true) {
        for (int i = 0; i < 11; i++) sn[i] = ' ';
        int bb = bl;
        char suffix[8]; int sl = 0;
        if (tail > 0) {
            int t = tail; char tmp[8]; int tn = 0;
            while (t > 0) { tmp[tn++] = (char)('0' + t % 10); t /= 10; }
            suffix[sl++] = '~'; while (tn > 0) suffix[sl++] = tmp[--tn];
            if (bb > 8 - sl) bb = 8 - sl;
        }
        for (int i = 0; i < bb; i++) sn[i] = (unsigned char)base[i];
        for (int i = 0; i < sl; i++) sn[bb + i] = (unsigned char)suffix[i];
        for (int i = 0; i < el; i++) sn[8 + i] = (unsigned char)ext[i];
        if (bl == 0) { sn[0] = '_'; }
        // is this short name already used in the folder?
        static DirScan ds; ds.dir = dir;
        bool used = false;
        scan_begin(&ds, dir);
        while (scan_next(&ds, &probe)) {
            unsigned int lba, off; static unsigned char sb[512];
            if (!dir_loc(dir, probe.index, &lba, &off, false) || !blk_read(lba, sb)) continue;
            bool same = true;
            for (int i = 0; i < 11; i++) if (sb[off + i] != sn[i]) same = false;
            if (same) { used = true; break; }
        }
        if (!used) break;
        plain = false; tail++;
        if (tail > 999) return false;
    }
    if (tail > 0) plain = false;
    int nl = plain ? 0 : (nlen + 12) / 13;
    int need = nl + 1;
    // --- find room: a run of "need" free entries (0xE5, or the unused end of the folder)
    int start = -1, run = 0;
    for (int i = 0;; i++) {
        unsigned char e[32];
        unsigned int lba, off;
        if (!dir_loc(dir, i, &lba, &off, false)) { if (start < 0) start = i; break; }      // ran out of folder: extend below
        dir_get(dir, i, e);
        if (e[0] == 0) { if (start < 0) start = i; break; }
        if (e[0] == 0xE5) { if (start < 0) start = i; run++; if (run == need) break; }
        else { start = -1; run = 0; }
    }
    // --- write the entries
    unsigned char ck = lfn_sum(sn);
    for (int k = 0; k < nl; k++) {
        int seq = nl - k;                                          // entries are stored last piece first
        unsigned char e[32];
        for (int i = 0; i < 32; i++) e[i] = 0;
        e[0] = (unsigned char)(seq | (k == 0 ? 0x40 : 0));
        e[11] = 0x0F; e[13] = ck;
        static const unsigned char pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
        for (int j = 0; j < 13; j++) {
            int at = (seq - 1) * 13 + j;
            unsigned int ch = at < nlen ? (unsigned char)name[at] : (at == nlen ? 0 : 0xFFFF);
            e[pos[j]] = (unsigned char)(ch & 0xFF); e[pos[j] + 1] = (unsigned char)(ch >> 8);
        }
        if (!dir_put(dir, start + k, e)) return false;
    }
    unsigned char e[32];
    for (int i = 0; i < 32; i++) e[i] = 0;
    for (int i = 0; i < 11; i++) e[i] = sn[i];
    e[11] = attr;
    e[14] = (unsigned char)g_stamp_time; e[15] = (unsigned char)(g_stamp_time >> 8);
    e[16] = (unsigned char)g_stamp_date; e[17] = (unsigned char)(g_stamp_date >> 8);
    e[18] = e[16]; e[19] = e[17];
    e[20] = (unsigned char)(cluster >> 16); e[21] = (unsigned char)(cluster >> 24);
    e[22] = e[14]; e[23] = e[15]; e[24] = e[16]; e[25] = e[17];
    e[26] = (unsigned char)cluster; e[27] = (unsigned char)(cluster >> 8);
    *(unsigned int*)(e + 28) = size;
    return dir_put(dir, start + nl, e);
}

static void dir_kill(unsigned int dir, int index, int lfn) {       // marks the entries of a file/folder as deleted
    for (int i = index - lfn; i <= index; i++) {
        unsigned char e[32];
        if (!dir_get(dir, i, e)) continue;
        e[0] = 0xE5;
        dir_put(dir, i, e);
    }
}

// ---- writing files ----
bool fat_wopen(unsigned int dir, const char* name, FatWriter* w) {
    if (!g_ok || !fat_name_valid(name)) return false;
    FatEntry old;
    if (fat_find(dir, name, &old)) {
        if (old.attr & FAT_DIR) return false;
        free_chain(old.cluster);
        dir_kill(old.dir, old.index, old.lfn);
    }
    w->dir = dir; w->first = 0; w->cur = 0; w->size = 0; w->sec = 0; w->fill = 0;
    int i = 0; for (; name[i] && i < 63; i++) w->name[i] = name[i]; w->name[i] = 0;
    return true;
}
static bool wflush(FatWriter* w) {
    if (w->fill == 0) return true;
    if (w->cur == 0 || (unsigned)w->sec == spc) {
        unsigned int c = alloc_cluster();
        if (!c) return false;
        if (w->cur) fat_set(w->cur, c); else w->first = c;
        w->cur = c; w->sec = 0;
    }
    for (int i = w->fill; i < 512; i++) w->buf[i] = 0;
    if (!blk_write(clba(w->cur) + w->sec, w->buf)) return false;
    w->sec++; w->fill = 0;
    return true;
}
bool fat_wwrite(FatWriter* w, const void* data, unsigned int n) {
    const unsigned char* p = (const unsigned char*)data;
    while (n > 0) {
        int room = 512 - w->fill;
        int take = (unsigned)room < n ? room : (int)n;
        for (int i = 0; i < take; i++) w->buf[w->fill + i] = p[i];
        w->fill += take; p += take; n -= take; w->size += take;
        if (w->fill == 512 && !wflush(w)) return false;
    }
    return true;
}
bool fat_wclose(FatWriter* w) {
    if (!wflush(w)) return false;
    if (!fat_flush()) return false;
    return dir_add(w->dir, w->name, 0x20, w->first, w->size);
}

// replaces the first sector of a file that was just written (its first cluster is remembered in the writer)
bool fat_wpatch_first(FatWriter* w, const void* sector512) {
    if (!g_ok || !w->first) return false;
    static unsigned char pb[512];
    const unsigned char* s = (const unsigned char*)sector512;
    for (int i = 0; i < 512; i++) pb[i] = s[i];
    return blk_write(clba(w->first), pb);
}

bool fat_mkdir(unsigned int dir, const char* name, unsigned int* new_cluster) {
    if (!g_ok || !fat_name_valid(name)) return false;
    FatEntry e;
    if (fat_find(dir, name, &e)) { if (new_cluster) *new_cluster = e.cluster; return (e.attr & FAT_DIR) != 0; }
    fat_stamp_now();
    unsigned int c = alloc_cluster();
    if (!c) return false;
    static unsigned char z[512];
    for (int i = 0; i < 512; i++) z[i] = 0;
    for (unsigned int s = 0; s < spc; s++) blk_write(clba(c) + s, z);
    for (int k = 0; k < 2; k++) {                                  // "." and ".."
        unsigned char d[32];
        for (int i = 0; i < 32; i++) d[i] = ' ';
        d[0] = '.'; if (k == 1) d[1] = '.';
        for (int i = 2; i < 11; i++) if (k == 0 || i > 2) d[i] = ' ';
        d[11] = FAT_DIR; for (int i = 12; i < 32; i++) d[i] = 0;
        unsigned int cl = (k == 0) ? c : (dir == root ? 0 : dir);
        d[20] = (unsigned char)(cl >> 16); d[21] = (unsigned char)(cl >> 24); d[26] = (unsigned char)cl; d[27] = (unsigned char)(cl >> 8);
        d[24] = (unsigned char)g_stamp_date; d[25] = (unsigned char)(g_stamp_date >> 8);
        dir_put(c, k, d);
    }
    if (!fat_flush()) return false;
    if (!dir_add(dir, name, FAT_DIR, c, 0)) return false;
    if (new_cluster) *new_cluster = c;
    return true;
}

bool fat_delete(const FatEntry* e) {
    if (!g_ok || e->index < 0) return false;
    if (e->attr & FAT_DIR) {
        for (int guard = 0; guard < 100000; guard++) {
            FatEntry kids[8];
            int n = fat_list(e->cluster, kids, 8);
            if (n == 0) break;
            for (int i = 0; i < n; i++) if (!fat_delete(&kids[i])) return false;
        }
    }
    free_chain(e->cluster);
    dir_kill(e->dir, e->index, e->lfn);
    return fat_flush();
}

bool fat_rename(const FatEntry* e, const char* new_name) {
    if (!g_ok || e->index < 0 || !fat_name_valid(new_name)) return false;
    FatEntry other;
    if (fat_find(e->dir, new_name, &other) && !(other.index == e->index)) return false;
    unsigned char sh[32];
    if (!dir_get(e->dir, e->index, sh)) return false;
    unsigned char attr = sh[11];
    // add the new entries first, then remove the old ones
    if (!dir_add(e->dir, new_name, attr, e->cluster, e->size)) return false;
    dir_kill(e->dir, e->index, e->lfn);
    return fat_flush();
}

bool fat_move(const FatEntry* e, unsigned int new_dir) {
    if (!g_ok || e->index < 0 || new_dir == e->dir) return false;
    if ((e->attr & FAT_DIR) && new_dir == e->cluster) return false;
    FatEntry other;
    if (fat_find(new_dir, e->name, &other)) return false;
    if (!dir_add(new_dir, e->name, e->attr, e->cluster, e->size)) return false;
    dir_kill(e->dir, e->index, e->lfn);
    if (e->attr & FAT_DIR) {                                       // a moved folder must point its ".." at the new parent
        unsigned char d[32];
        if (dir_get(e->cluster, 1, d)) {
            unsigned int cl = (new_dir == root) ? 0 : new_dir;
            d[20] = (unsigned char)(cl >> 16); d[21] = (unsigned char)(cl >> 24); d[26] = (unsigned char)cl; d[27] = (unsigned char)(cl >> 8);
            dir_put(e->cluster, 1, d);
        }
    }
    return fat_flush();
}

static unsigned char copybuf[16384];
static bool copy_rec(const FatEntry* e, unsigned int dst_dir, const char* name, int depth) {
    if (depth > 10) return false;
    if (e->attr & FAT_DIR) {
        unsigned int nc;
        if (e->cluster == dst_dir) return false;                   // a folder cannot be copied into itself
        if (!fat_mkdir(dst_dir, name, &nc)) return false;
        if (nc == e->cluster) return false;
        for (int skip = 0;; skip += 16) {                          // children in batches of 16
            FatEntry kids[16];
            int n = fat_list_range(e->cluster, skip, kids, 16);
            if (n == 0) break;
            for (int i = 0; i < n; i++) if (!copy_rec(&kids[i], nc, kids[i].name, depth + 1)) return false;
            if (n < 16) break;
        }
        return true;
    }
    FatWriter w;
    if (!fat_wopen(dst_dir, name, &w)) return false;
    FatCursor cur = { 0, 0, 0 };
    unsigned int off = 0;
    while (off < e->size) {
        int got = fat_read(&cur, e->cluster, e->size, off, copybuf, sizeof(copybuf));
        if (got <= 0) return false;
        if (!fat_wwrite(&w, copybuf, (unsigned)got)) return false;
        off += (unsigned)got;
    }
    return fat_wclose(&w);
}
bool fat_copy(const FatEntry* e, unsigned int dst_dir, const char* new_name) {
    if (!g_ok || !fat_name_valid(new_name)) return false;
    FatEntry other;
    if (fat_find(dst_dir, new_name, &other)) return false;
    return copy_rec(e, dst_dir, new_name, 0);
}

bool fat_read_file(const char* path, void* dst, unsigned int max, unsigned int* got) {
    FatEntry e;
    if (!fat_resolve(path, &e) || (e.attr & FAT_DIR)) return false;
    FatCursor c = { 0, 0, 0 };
    unsigned int n = e.size < max ? e.size : max;
    int r = n ? fat_read(&c, e.cluster, e.size, 0, dst, n) : 0;
    if (got) *got = (unsigned)r;
    return r >= 0;
}
bool fat_write_file(const char* path, const void* data, unsigned int n) {
    int len = slen(path), cut = len;
    while (cut > 0 && path[cut - 1] != '/') cut--;
    char folder[128]; int fl = cut > 1 ? cut - 1 : 1;
    if (fl > 127) return false;
    for (int i = 0; i < fl; i++) folder[i] = path[i];
    folder[fl] = 0;
    FatEntry d;
    if (cut == 0) { folder[0] = '/'; folder[1] = 0; }
    if (!fat_resolve(folder, &d) || !(d.attr & FAT_DIR)) return false;
    FatWriter w;
    if (!fat_wopen(d.cluster, path + cut, &w)) return false;
    if (!fat_wwrite(&w, data, n)) return false;
    return fat_wclose(&w);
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
