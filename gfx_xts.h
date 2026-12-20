// gfx_xts.h - AES-128-XTS (IEEE 1619) for whole-drive encryption, one 512 byte sector at a time.
//
// Why XTS: a disk sector is rewritten again and again, so a plain stream cipher (the same key stream every time) would leak the XOR of
// the old and new data. XTS is made for this: every 16 byte block of every sector gets its own "tweak" (derived from the sector number),
// so the same data at two places looks different, and rewriting a sector reuses nothing dangerous.
//
// Speed without lookup tables: the AES here is "bitsliced". A sector is exactly 32 blocks, and 32 is the width of a CPU word, so the
// 32 blocks are turned on their side (word k of byte b holds bit k of byte b of all 32 blocks) and every AES step is done with plain
// AND / XOR on whole words. There are no table lookups that depend on secret data, so nothing about the key leaks through the cache.
#ifndef GFX_XTS_H
#define GFX_XTS_H
#include <stdint.h>

struct Xts {
    uint32_t rkm[11 * 128];     // data key: round keys as bitsliced masks (all ones / all zeros per key bit)
    uint32_t rk2[44];           // tweak key: ordinary round keys
};

// key = 32 bytes: the first 16 are the data key, the last 16 the tweak key (they must differ; random keys do)
void xts_init(Xts* x, const uint8_t key[32]);
// unit = the sector number counted from the start of the encrypted area. in and out may be the same buffer.
void xts_encrypt_sector(const Xts* x, uint64_t unit, const uint8_t in[512], uint8_t out[512]);
void xts_decrypt_sector(const Xts* x, uint64_t unit, const uint8_t in[512], uint8_t out[512]);
void xts_wipe(Xts* x);
#endif
