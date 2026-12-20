// gfx_tls_aes.cpp - AES-128-GCM without lookup tables. See gfx_tls_aes.h.
//
// AES works on 16 bytes arranged as a 4x4 square. Here the square is four 32-bit words: word c is column c, and byte r of that word
// (least significant byte first) is row r. Everything below treats four bytes at a time ("packed"), which also makes it quick enough.
#include "gfx_tls_aes.h"

typedef uint32_t u32;
static void aes_zero(void* d, int n) { volatile uint8_t* a = (volatile uint8_t*)d; while (n--) *a++ = 0; }

// multiply every byte by 2 in GF(2^8) (the AES field, x^8 + x^4 + x^3 + x + 1)
static u32 xt(u32 a) { return ((a & 0x7f7f7f7fu) << 1) ^ (((a >> 7) & 0x01010101u) * 0x1b); }
// multiply the four bytes of a by the four bytes of b (byte by byte), always doing all 8 steps
static u32 gmul(u32 a, u32 b) {
    u32 r = 0;
    for (int i = 0; i < 8; i++) { r ^= a & (((b >> i) & 0x01010101u) * 0xffu); a = xt(a); }
    return r;
}
// byte-wise rotate left by k bits (1..7) inside every byte
static u32 rl(u32 b, int k) { return ((b << k) & (((0xffu << k) & 0xffu) * 0x01010101u)) | ((b >> (8 - k)) & ((0xffu >> (8 - k)) * 0x01010101u)); }
// the AES S-box for four bytes: inverse in GF(2^8) (x^254, and 0 stays 0), then the affine map
static u32 subw(u32 x) {
    u32 x2 = gmul(x, x), x3 = gmul(x2, x);
    u32 x6 = gmul(x3, x3), x12 = gmul(x6, x6), x15 = gmul(x12, x3);
    u32 x30 = gmul(x15, x15), x60 = gmul(x30, x30), x120 = gmul(x60, x60), x240 = gmul(x120, x120);
    u32 x252 = gmul(x240, x12), inv = gmul(x252, x2);
    return inv ^ rl(inv, 1) ^ rl(inv, 2) ^ rl(inv, 3) ^ rl(inv, 4) ^ 0x63636363u;
}
static u32 rotr(u32 v, int n) { return (v >> n) | (v << (32 - n)); }
static u32 ld_le(const uint8_t* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static void st_le(uint8_t* p, u32 v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static u32 ld_be(const uint8_t* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3]; }
static void st_be(uint8_t* p, u32 v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static void key_expand(u32 rk[44], const uint8_t key[16]) {
    for (int i = 0; i < 4; i++) rk[i] = ld_le(key + 4 * i);
    u32 rcon = 1;
    for (int i = 4; i < 44; i += 4) {
        u32 t = subw(rotr(rk[i - 1], 8)) ^ rcon;               // RotWord + SubWord + round constant
        rk[i] = rk[i - 4] ^ t;
        rk[i + 1] = rk[i - 3] ^ rk[i];
        rk[i + 2] = rk[i - 2] ^ rk[i + 1];
        rk[i + 3] = rk[i - 1] ^ rk[i + 2];
        rcon = xt(rcon) & 0xffu;
    }
}

static void aes_block(const u32 rk[44], const uint8_t in[16], uint8_t out[16]) {
    u32 s[4], t[4];
    for (int c = 0; c < 4; c++) s[c] = ld_le(in + 4 * c) ^ rk[c];
    for (int round = 1; round <= 10; round++) {
        for (int c = 0; c < 4; c++) s[c] = subw(s[c]);                                  // SubBytes
        for (int c = 0; c < 4; c++)                                                     // ShiftRows
            t[c] = (s[c] & 0x000000ffu) | (s[(c + 1) & 3] & 0x0000ff00u) | (s[(c + 2) & 3] & 0x00ff0000u) | (s[(c + 3) & 3] & 0xff000000u);
        if (round < 10) {
            for (int c = 0; c < 4; c++) {                                               // MixColumns: out_r = 2a_r + 3a_(r+1) + a_(r+2) + a_(r+3)
                u32 w = t[c], r1 = rotr(w, 8);
                s[c] = xt(w) ^ xt(r1) ^ r1 ^ rotr(w, 16) ^ rotr(w, 24);
            }
        } else {
            for (int c = 0; c < 4; c++) s[c] = t[c];
        }
        for (int c = 0; c < 4; c++) s[c] ^= rk[4 * round + c];                          // AddRoundKey
    }
    for (int c = 0; c < 4; c++) st_le(out + 4 * c, s[c]);
    aes_zero(s, sizeof(s)); aes_zero(t, sizeof(t));
}

// ---- GHASH: multiplication in GF(2^128) the way GCM defines it, bit by bit (no tables, no secret-dependent branches) ----
static void gf128_mul(u32 x[4], const u32 h[4]) {        // x = x * h
    u32 z[4] = {0, 0, 0, 0}, v[4] = { h[0], h[1], h[2], h[3] };
    for (int i = 0; i < 128; i++) {
        u32 bit = (x[i >> 5] >> (31 - (i & 31))) & 1u;
        u32 m = 0u - bit;
        for (int k = 0; k < 4; k++) z[k] ^= v[k] & m;
        u32 lsb = v[3] & 1u, r = (0u - lsb) & 0xE1000000u;
        v[3] = (v[3] >> 1) | (v[2] << 31); v[2] = (v[2] >> 1) | (v[1] << 31); v[1] = (v[1] >> 1) | (v[0] << 31); v[0] = (v[0] >> 1) ^ r;
    }
    for (int k = 0; k < 4; k++) x[k] = z[k];
}
static void ghash_blocks(u32 y[4], const u32 h[4], const uint8_t* d, int len) {   // zero-pads the last partial block
    while (len > 0) {
        uint8_t b[16];
        int n = len < 16 ? len : 16;
        for (int i = 0; i < 16; i++) b[i] = i < n ? d[i] : 0;
        for (int k = 0; k < 4; k++) y[k] ^= ld_be(b + 4 * k);
        gf128_mul(y, h);
        d += n; len -= n;
    }
}

void aesgcm_init(AesGcm* g, const uint8_t key[16]) {
    key_expand(g->rk, key);
    uint8_t z[16] = {0}, hb[16];
    aes_block(g->rk, z, hb);
    for (int k = 0; k < 4; k++) g->h[k] = ld_be(hb + 4 * k);
    aes_zero(hb, 16);
}
void aesgcm_wipe(AesGcm* g) { aes_zero(g, sizeof(*g)); }
// plain AES-128 pieces for other users of this file (the drive encryption's tweak and key schedule)
void aes128_expand_key(uint32_t rk[44], const uint8_t key[16]) { key_expand(rk, key); }
void aes128_encrypt_block(const uint32_t rk[44], const uint8_t in[16], uint8_t out[16]) { aes_block(rk, in, out); }

static void ctr_xor(const AesGcm* g, const uint8_t nonce[12], const uint8_t* in, int len, uint8_t* out) {
    uint8_t cb[16], ks[16];
    for (int i = 0; i < 12; i++) cb[i] = nonce[i];
    u32 ctr = 2;                                                       // block 1 is the tag mask; data starts at counter 2
    for (int off = 0; off < len; off += 16) {
        st_be(cb + 12, ctr++);
        aes_block(g->rk, cb, ks);
        int n = len - off < 16 ? len - off : 16;
        for (int i = 0; i < n; i++) out[off + i] = in[off + i] ^ ks[i];
    }
    aes_zero(ks, 16);
}
static void make_tag(const AesGcm* g, const uint8_t nonce[12], const uint8_t* aad, int aadlen, const uint8_t* ct, int len, uint8_t tag[16]) {
    u32 y[4] = {0, 0, 0, 0};
    ghash_blocks(y, g->h, aad, aadlen);
    ghash_blocks(y, g->h, ct, len);
    uint8_t lens[16];
    unsigned long long ab = (unsigned long long)aadlen * 8u, cb = (unsigned long long)len * 8u;
    st_be(lens, (u32)(ab >> 32)); st_be(lens + 4, (u32)ab); st_be(lens + 8, (u32)(cb >> 32)); st_be(lens + 12, (u32)cb);
    ghash_blocks(y, g->h, lens, 16);
    uint8_t j0[16], mask[16];
    for (int i = 0; i < 12; i++) j0[i] = nonce[i];
    st_be(j0 + 12, 1);
    aes_block(g->rk, j0, mask);
    for (int k = 0; k < 4; k++) st_be(tag + 4 * k, y[k]);
    for (int i = 0; i < 16; i++) tag[i] ^= mask[i];
    aes_zero(mask, 16);
}

void aesgcm_seal(const AesGcm* g, const uint8_t nonce[12], const uint8_t* aad, int aadlen, const uint8_t* plain, int len, uint8_t* out, uint8_t tag[16]) {
    ctr_xor(g, nonce, plain, len, out);
    make_tag(g, nonce, aad, aadlen, out, len, tag);
}
int aesgcm_open(const AesGcm* g, const uint8_t nonce[12], const uint8_t* aad, int aadlen, const uint8_t* ct, int len, const uint8_t tag[16], uint8_t* out) {
    uint8_t t[16];
    make_tag(g, nonce, aad, aadlen, ct, len, t);
    uint8_t diff = 0;
    for (int i = 0; i < 16; i++) diff |= (uint8_t)(t[i] ^ tag[i]);   // compare all 16 bytes, no early exit
    if (diff) return -1;
    ctr_xor(g, nonce, ct, len, out);
    return 0;
}
