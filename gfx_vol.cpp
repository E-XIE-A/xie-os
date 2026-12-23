// gfx_vol.cpp - whole-drive encryption (AES-128-XTS) for the data drive. See gfx_vol.h.
//
// Disk layout of an encrypted data drive:
//   sector 0      the partition table (plain). The FAT32 entry's type is changed from 0x0C to 0xDA so that Windows does not offer to
//                 "format" what it cannot read, and so that XIE can tell the drive is encrypted.
//   sectors 8, 9  the header (plain): magic, size, and one 104 byte slot per user (see Slot). Nothing in it helps an attacker
//                 without a password: the slots hold the volume key sealed with Argon2id-derived keys.
//   partition     encrypted sector by sector (XTS "data unit" = sector number counted from the partition start).
#include "gfx_vol.h"
#include "gfx_blk.h"
#include "gfx_crypto.h"
#include "gfx_xts.h"

typedef unsigned char u8;
typedef unsigned int u32;
#define HDR_LBA   8
#define ENC_IDE   0xDA                 // encrypted partition type on the separate IDE data drive (as before)
#define ENC_DISK  0xDB                 // ... on a stick / SATA / NVMe disk: 0xDA already means "XIE system partition" there
#define MAGIC     0x56454958u            // "XIEV"
#define NSLOTS    6

struct Slot { char name[16]; u8 salt[16]; u8 nonce[24]; u8 sealed[48]; };         // 104 bytes: 32 byte key + 16 byte tag
struct Hdr {
    u32 magic, version, state, part_start, enc_sectors, orig_type, r2, r3;       // state: 1 = being converted, 2 = ready
    Slot slot[NSLOTS];
    u8 pad[1024 - 32 - NSLOTS * 104];
};
static Hdr g_hdr;
static Xts g_xts;
static u8 g_vk[32];
static int g_state = 0;                  // see vol_state()
static bool g_inited = false;
static u32 g_start = 0;
static int g_ent = 0;                    // which of the 4 partition list entries is the data partition
static u32 g_enc = ENC_IDE;              // the type an encrypted data partition gets on this disk
static bool kind_ok(int k) { return k == 1 || k >= 3; }   // 1 IDE data drive, 3 USB stick, 4 SATA, 5 NVMe (not 2: BIOS disk calls)
static u8 g_sec[512];                    // scratch sector (the kernel runs one thing at a time)

static void wipe(void* d, int n) { volatile u8* a = (volatile u8*)d; while (n--) *a++ = 0; }
static u32 le32(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void put_name(char dst[16], const char* name) { int i = 0; for (; i < 15 && name[i]; i++) dst[i] = name[i]; for (; i < 16; i++) dst[i] = 0; }
static bool name_is(const char slot[16], const char* name) {
    int i = 0; for (; i < 15 && name[i]; i++) if (slot[i] != name[i]) return false;
    return slot[i] == 0 && (name[i] == 0 || i == 15);
}

static bool read_hdr() {
    u8* h = (u8*)&g_hdr;
    return blk_disk_read(HDR_LBA, h) && blk_disk_read(HDR_LBA + 1, h + 512);
}
static bool write_hdr() {
    const u8* h = (const u8*)&g_hdr;
    return blk_disk_write(HDR_LBA, h) && blk_disk_write(HDR_LBA + 1, h + 512);
}

static void init() {
    if (g_inited) return;
    g_inited = true; g_state = 0;
    int k = blk_kind();
    if (!kind_ok(k)) return;
    if (!blk_disk_read(0, g_sec) || g_sec[510] != 0x55 || g_sec[511] != 0xAA) return;
    if (k == 1) { g_ent = 0; g_enc = ENC_IDE; }
    else { g_enc = ENC_DISK; g_ent = -1; for (int i = 0; i < 4; i++) if (g_sec[446 + 16 * i + 4] == ENC_DISK) g_ent = i; if (g_ent < 0) { g_ent = 0; return; } }
    if (g_sec[446 + 16 * g_ent + 4] != g_enc) return;
    g_start = le32(g_sec + 446 + 16 * g_ent + 8);
    if (!read_hdr() || g_hdr.magic != MAGIC || g_hdr.version != 1 || g_hdr.part_start != g_start) { g_state = 3; return; }
    g_state = (g_hdr.state == 2) ? 1 : 3;
}

int vol_state() { init(); return g_state; }
bool vol_active() { init(); return g_state != 0; }

bool vol_read(unsigned int lba, void* buf) {
    if (g_state == 2) {
        if (lba == 0) { if (!blk_disk_read(0, buf)) return false; ((u8*)buf)[446 + 16 * g_ent + 4] = (u8)g_hdr.orig_type; return true; }   // FAT code sees a normal FAT32 entry
        if (lba >= g_start && lba - g_start < g_hdr.enc_sectors) {
            static u8 t[512];
            if (!blk_disk_read(lba, t)) return false;
            xts_decrypt_sector(&g_xts, lba - g_start, t, (u8*)buf);
            wipe(t, 512);
            return true;
        }
        return blk_disk_read(lba, buf);
    }
    if (lba == 0) return blk_disk_read(0, buf);                         // locked: only the partition table can be read
    return false;
}
bool vol_write(unsigned int lba, const void* buf) {
    if (g_state != 2) return false;
    if (lba == HDR_LBA || lba == HDR_LBA + 1) return false;            // the header is never written through the normal path
    if (lba == 0) { static u8 m[512]; const u8* s = (const u8*)buf; for (int i = 0; i < 512; i++) m[i] = s[i]; m[446 + 16 * g_ent + 4] = g_enc; return blk_disk_write(0, m); }
    if (lba >= g_start && lba - g_start < g_hdr.enc_sectors) {
        static u8 t[512];
        xts_encrypt_sector(&g_xts, lba - g_start, (const u8*)buf, t);
        bool ok = blk_disk_write(lba, t);
        wipe(t, 512);
        return ok;
    }
    return blk_disk_write(lba, buf);
}

// ---- slots ----
static int make_slot(Slot* s, const char* user, const char* pw, const u8 vk[32]) {
    u8 kek[32];
    put_name(s->name, user);
    crypto_random(s->salt, 16); crypto_random(s->nonce, 24);
    if (crypto_password_hash(kek, pw, (size_t)slen(pw), s->salt, CRYPTO_PW_KIB, CRYPTO_PW_PASSES) != 0) return 5;
    crypto_lock(s->sealed, vk, 32, kek, s->nonce, (const u8*)s->name, 16);       // the name is authenticated: a slot cannot be relabelled
    wipe(kek, 32);
    return 0;
}
static int open_slot(const Slot* s, const char* pw, u8 vk[32]) {       // 0 ok, 3 wrong password, 5 memory
    u8 kek[32];
    if (crypto_password_hash(kek, pw, (size_t)slen(pw), s->salt, CRYPTO_PW_KIB, CRYPTO_PW_PASSES) != 0) return 5;
    int r = crypto_unlock(vk, s->sealed, 48, kek, s->nonce, (const u8*)s->name, 16);
    wipe(kek, 32);
    return r == 0 ? 0 : 3;
}
static int find_slot(const char* user) { for (int i = 0; i < NSLOTS; i++) if (g_hdr.slot[i].name[0] && name_is(g_hdr.slot[i].name, user)) return i; return -1; }
static int used_slots() { int n = 0; for (int i = 0; i < NSLOTS; i++) if (g_hdr.slot[i].name[0]) n++; return n; }

int vol_slot_name(int i, char* out) {
    init();
    if (g_state == 0 || g_state == 3 || i < 0 || i >= NSLOTS || !g_hdr.slot[i].name[0]) return 0;
    for (int k = 0; k < 16; k++) out[k] = g_hdr.slot[i].name[k];
    return 1;
}

int vol_unlock(const char* user, const char* pw) {
    init();
    if (g_state == 0) return 1;
    if (g_state == 3) return 4;
    if (g_state == 2) return 0;
    int s = find_slot(user);
    if (s < 0) return 2;
    if (!pw[0]) return 3;
    u8 vk[32];
    int r = open_slot(&g_hdr.slot[s], pw, vk);
    if (r != 0) { wipe(vk, 32); return r; }
    for (int i = 0; i < 32; i++) g_vk[i] = vk[i];
    xts_init(&g_xts, vk);
    wipe(vk, 32);
    g_state = 2;
    return 0;
}

int vol_rewrap(const char* user, const char* oldpw, const char* newpw) {
    init();
    if (g_state == 0 || g_state == 3) return 1;
    int s = find_slot(user);
    if (s < 0) return 1;
    u8 vk[32];
    int r = open_slot(&g_hdr.slot[s], oldpw, vk);
    if (r != 0) { wipe(vk, 32); return r; }
    Slot ns;
    r = make_slot(&ns, user, newpw, vk);
    wipe(vk, 32);
    if (r != 0) return r;
    g_hdr.slot[s] = ns;
    wipe(&ns, sizeof(ns));
    return write_hdr() ? 0 : 4;
}

int vol_add_user(const char* user, const char* pw) {
    init();
    if (g_state != 2) return 2;
    if (!user[0] || !pw[0]) return 6;
    int s = find_slot(user);
    if (s < 0) for (int i = 0; i < NSLOTS; i++) if (!g_hdr.slot[i].name[0]) { s = i; break; }
    if (s < 0) return 1;
    Slot ns;
    int r = make_slot(&ns, user, pw, g_vk);
    if (r != 0) return r;
    g_hdr.slot[s] = ns;
    wipe(&ns, sizeof(ns));
    return write_hdr() ? 0 : 4;
}

int vol_remove_user(const char* user) {
    init();
    if (g_state == 0 || g_state == 3) return 0;
    int s = find_slot(user);
    if (s < 0) return 0;
    if (used_slots() <= 1) return 1;                                   // never remove the last key: the drive would be lost for good
    wipe(&g_hdr.slot[s], sizeof(Slot));
    return write_hdr() ? 0 : 4;
}

// ---- converting the whole drive ----
static void pr(void (*progress)(unsigned int, unsigned int), unsigned int d, unsigned int t) { if (progress) progress(d, t); }

int vol_encrypt(const char* user, const char* pw, void (*progress)(unsigned int, unsigned int)) {
    init();
    int k = blk_kind();
    if (!kind_ok(k)) return 1;
    if (g_state != 0) return 2;
    if (!user[0] || !pw[0]) return 6;
    static u8 mbr[512], bpb[512];
    if (!blk_disk_read(0, mbr)) return 4;
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) return 3;
    if (k == 1) { g_ent = 0; g_enc = ENC_IDE; }
    else {                                                              // the entry of the data partition XIE uses right now
        g_enc = ENC_DISK; g_ent = -1;
        for (int i = 0; i < 4; i++) if (le32(mbr + 446 + 16 * i + 8) == blk_data_start()) g_ent = i;
        if (g_ent < 0) return 3;
    }
    u8 type = mbr[446 + 16 * g_ent + 4];
    if (type != 0x0B && type != 0x0C) return 3;
    u32 start = le32(mbr + 446 + 16 * g_ent + 8);
    if (start < 16 || start > 0x40000000u) return 3;                    // the header lives in the gap before the partition
    for (int s = 0; s < 2; s++) {                                       // that gap must really be empty
        if (!blk_disk_read(HDR_LBA + s, g_sec)) return 4;
        for (int i = 0; i < 512; i++) if (g_sec[i]) return 3;
    }
    if (!blk_disk_read(start, bpb)) return 4;
    if ((bpb[11] | (bpb[12] << 8)) != 512 || bpb[510] != 0x55 || bpb[511] != 0xAA) return 3;
    u32 total = le32(bpb + 32);
    if (total == 0) return 3;
    u8 vk[32];
    crypto_random(vk, 32);
    for (unsigned i = 0; i < sizeof(g_hdr); i++) ((u8*)&g_hdr)[i] = 0;
    int r = make_slot(&g_hdr.slot[0], user, pw, vk);
    if (r != 0) { wipe(vk, 32); return r; }
    g_hdr.magic = MAGIC; g_hdr.version = 1; g_hdr.state = 1; g_hdr.part_start = start; g_hdr.enc_sectors = total; g_hdr.orig_type = type;
    g_start = start;
    // Order matters for a power cut: first the header (marked "being converted"), then the partition type, then the data.
    if (!write_hdr()) { wipe(vk, 32); return 4; }
    mbr[446 + 16 * g_ent + 4] = g_enc;
    if (!blk_disk_write(0, mbr)) { wipe(vk, 32); return 4; }
    xts_init(&g_xts, vk);
    for (int i = 0; i < 32; i++) g_vk[i] = vk[i];
    wipe(vk, 32);
    static u8 a[512], b[512];
    for (u32 i = 0; i < total; i++) {
        if ((i & 1023) == 0) pr(progress, i, total);
        if (!blk_disk_read(start + i, a)) return 4;
        xts_encrypt_sector(&g_xts, i, a, b);
        if (!blk_disk_write(start + i, b)) return 4;
    }
    wipe(a, 512); wipe(b, 512);
    g_hdr.state = 2;
    if (!write_hdr()) return 4;
    g_state = 2;
    pr(progress, total, total);
    return 0;
}

int vol_decrypt(void (*progress)(unsigned int, unsigned int)) {
    init();
    if (g_state != 2) return 2;
    u32 total = g_hdr.enc_sectors, start = g_start;
    g_hdr.state = 1;                                                    // from here on the drive is "half converted" until the end
    if (!write_hdr()) { g_hdr.state = 2; return 4; }
    static u8 a[512], b[512];
    for (u32 i = 0; i < total; i++) {
        if ((i & 1023) == 0) pr(progress, i, total);
        if (!blk_disk_read(start + i, a)) return 4;
        xts_decrypt_sector(&g_xts, i, a, b);
        if (!blk_disk_write(start + i, b)) return 4;
    }
    wipe(a, 512); wipe(b, 512);
    static u8 mbr[512];
    if (!blk_disk_read(0, mbr)) return 4;
    mbr[446 + 16 * g_ent + 4] = (u8)g_hdr.orig_type;
    if (!blk_disk_write(0, mbr)) return 4;
    for (int i = 0; i < 512; i++) mbr[i] = 0;
    if (!blk_disk_write(HDR_LBA, mbr) || !blk_disk_write(HDR_LBA + 1, mbr)) return 4;     // header gone: no slots, no sealed keys left behind
    xts_wipe(&g_xts); wipe(g_vk, 32); wipe(&g_hdr, sizeof(g_hdr));
    g_state = 0;
    pr(progress, total, total);
    return 0;
}
