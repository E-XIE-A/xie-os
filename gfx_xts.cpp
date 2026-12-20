// gfx_xts.cpp - AES-128-XTS with a bitsliced, table-free AES. See gfx_xts.h.
//
// Layout of the bitsliced state: st[b*8 + k] is a 32 bit word. Bit l of that word = bit k of byte b of block l (l = 0..31).
// A byte position b is the usual AES one: b = 4*column + row.
// An "element" below means 8 consecutive words (one GF(2^8) value for each of the 32 blocks); element[k] = bit k (x^k).
#include "gfx_xts.h"
#include "gfx_tls_aes.h"

typedef uint32_t u32;
static void zero(void* d, int n) { volatile uint8_t* a = (volatile uint8_t*)d; while (n--) *a++ = 0; }

// ---- GF(2^8) arithmetic on 32 lanes at once (modulus x^8 + x^4 + x^3 + x + 1) ----
static void gf_reduce(u32 t[15], u32 r[8]) {
    for (int i = 14; i >= 8; i--) {                     // x^i = x^(i-4) + x^(i-5) + x^(i-7) + x^(i-8)
        t[i - 4] ^= t[i]; t[i - 5] ^= t[i]; t[i - 7] ^= t[i]; t[i - 8] ^= t[i];
    }
    for (int i = 0; i < 8; i++) r[i] = t[i];
}
static void gf_mul(const u32 a[8], const u32 b[8], u32 r[8]) {
    u32 t[15];
    for (int i = 0; i < 15; i++) t[i] = 0;
    for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++) t[i + j] ^= a[i] & b[j];
    gf_reduce(t, r);
}
static void gf_sq(const u32 a[8], u32 r[8]) {            // squaring only spreads the bits apart: x^k -> x^(2k)
    u32 t[15];
    for (int i = 0; i < 15; i++) t[i] = 0;
    for (int i = 0; i < 8; i++) t[2 * i] = a[i];
    gf_reduce(t, r);
}
static void gf_inv(const u32 x[8], u32 r[8]) {          // x^254 = x^-1 (and 0 stays 0)
    u32 x2[8], x3[8], x6[8], x7[8], x14[8], x15[8], a[8], b[8];
    gf_sq(x, x2); gf_mul(x2, x, x3); gf_sq(x3, x6); gf_mul(x6, x, x7); gf_sq(x7, x14); gf_mul(x14, x, x15);
    gf_sq(x15, a); gf_sq(a, b); gf_sq(b, a); gf_sq(a, b);          // x15^16 = x^240
    gf_mul(b, x14, r);
}
static void sbox(u32 e[8]) {                            // SubBytes for one byte position
    u32 y[8], o[8];
    gf_inv(e, y);
    for (int i = 0; i < 8; i++) o[i] = y[i] ^ y[(i + 4) & 7] ^ y[(i + 5) & 7] ^ y[(i + 6) & 7] ^ y[(i + 7) & 7];
    o[0] = ~o[0]; o[1] = ~o[1]; o[5] = ~o[5]; o[6] = ~o[6];            // ^ 0x63
    for (int i = 0; i < 8; i++) e[i] = o[i];
}
static void inv_sbox(u32 e[8]) {
    u32 z[8], y[8];
    for (int i = 0; i < 8; i++) z[i] = e[(i + 2) & 7] ^ e[(i + 5) & 7] ^ e[(i + 7) & 7];
    z[0] = ~z[0]; z[2] = ~z[2];                                         // ^ 0x05
    gf_inv(z, y);
    for (int i = 0; i < 8; i++) e[i] = y[i];
}
static void xtime(const u32 a[8], u32 r[8]) {          // multiply by 2
    r[0] = a[7]; r[1] = a[0] ^ a[7]; r[2] = a[1]; r[3] = a[2] ^ a[7]; r[4] = a[3] ^ a[7]; r[5] = a[4]; r[6] = a[5]; r[7] = a[6];
}

static void sub_bytes(u32* st) { for (int b = 0; b < 16; b++) sbox(st + b * 8); }
static void inv_sub_bytes(u32* st) { for (int b = 0; b < 16; b++) inv_sbox(st + b * 8); }
static void shift_rows(u32* st, bool inverse) {
    u32 t[128];
    for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) {
        int from = inverse ? (((c - r) & 3) * 4 + r) : (((c + r) & 3) * 4 + r);
        for (int k = 0; k < 8; k++) t[(c * 4 + r) * 8 + k] = st[from * 8 + k];
    }
    for (int i = 0; i < 128; i++) st[i] = t[i];
}
static void mix_columns(u32* st) {
    for (int c = 0; c < 4; c++) {
        u32* a0 = st + (c * 4) * 8; u32* a1 = a0 + 8; u32* a2 = a1 + 8; u32* a3 = a2 + 8;
        u32 t[8], s01[8], s12[8], s23[8], s30[8], x[8];
        u32 n0[8], n1[8], n2[8], n3[8];
        for (int k = 0; k < 8; k++) { t[k] = a0[k] ^ a1[k] ^ a2[k] ^ a3[k]; s01[k] = a0[k] ^ a1[k]; s12[k] = a1[k] ^ a2[k]; s23[k] = a2[k] ^ a3[k]; s30[k] = a3[k] ^ a0[k]; }
        xtime(s01, x); for (int k = 0; k < 8; k++) n0[k] = a0[k] ^ t[k] ^ x[k];
        xtime(s12, x); for (int k = 0; k < 8; k++) n1[k] = a1[k] ^ t[k] ^ x[k];
        xtime(s23, x); for (int k = 0; k < 8; k++) n2[k] = a2[k] ^ t[k] ^ x[k];
        xtime(s30, x); for (int k = 0; k < 8; k++) n3[k] = a3[k] ^ t[k] ^ x[k];
        for (int k = 0; k < 8; k++) { a0[k] = n0[k]; a1[k] = n1[k]; a2[k] = n2[k]; a3[k] = n3[k]; }
    }
}
static void inv_mix_columns(u32* st) {                  // pre-step u = 4(a0+a2), v = 4(a1+a3), then the ordinary MixColumns
    for (int c = 0; c < 4; c++) {
        u32* a0 = st + (c * 4) * 8; u32* a1 = a0 + 8; u32* a2 = a1 + 8; u32* a3 = a2 + 8;
        u32 u[8], v[8], t[8], w[8];
        for (int k = 0; k < 8; k++) { u[k] = a0[k] ^ a2[k]; v[k] = a1[k] ^ a3[k]; }
        xtime(u, t); xtime(t, u); xtime(v, w); xtime(w, v);
        for (int k = 0; k < 8; k++) { a0[k] ^= u[k]; a2[k] ^= u[k]; a1[k] ^= v[k]; a3[k] ^= v[k]; }
    }
    mix_columns(st);
}
static void add_key(u32* st, const u32* m) { for (int i = 0; i < 128; i++) st[i] ^= m[i]; }

static void encrypt32(const Xts* x, u32* st) {
    add_key(st, x->rkm);
    for (int round = 1; round <= 10; round++) {
        sub_bytes(st); shift_rows(st, false);
        if (round < 10) mix_columns(st);
        add_key(st, x->rkm + round * 128);
    }
}
static void decrypt32(const Xts* x, u32* st) {
    add_key(st, x->rkm + 10 * 128);
    for (int round = 9; round >= 0; round--) {
        shift_rows(st, true); inv_sub_bytes(st);
        add_key(st, x->rkm + round * 128);
        if (round > 0) inv_mix_columns(st);
    }
}

// ---- turning 32 blocks on their side and back ----
static void to_slices(const uint8_t blocks[512], u32* st) {            // blocks[l*16 + b]
    for (int i = 0; i < 128; i++) st[i] = 0;
    for (int l = 0; l < 32; l++) for (int b = 0; b < 16; b++) {
        u32 v = blocks[l * 16 + b];
        for (int k = 0; k < 8; k++) st[b * 8 + k] |= ((v >> k) & 1u) << l;
    }
}
static void from_slices(const u32* st, uint8_t blocks[512]) {
    for (int l = 0; l < 32; l++) for (int b = 0; b < 16; b++) {
        u32 v = 0;
        for (int k = 0; k < 8; k++) v |= ((st[b * 8 + k] >> l) & 1u) << k;
        blocks[l * 16 + b] = (uint8_t)v;
    }
}

// ---- XTS tweaks: T0 = AES_k2(unit), T(j+1) = T(j) * x in GF(2^128) (little endian byte order, reduction 0x87) ----
static void make_tweaks(const Xts* x, uint64_t unit, uint8_t T[512]) {
    uint8_t in[16];
    for (int i = 0; i < 16; i++) in[i] = 0;
    for (int i = 0; i < 8; i++) in[i] = (uint8_t)(unit >> (8 * i));
    aes128_encrypt_block(x->rk2, in, T);
    for (int j = 1; j < 32; j++) {
        const uint8_t* p = T + (j - 1) * 16; uint8_t* q = T + j * 16;
        uint8_t carry = 0;
        for (int i = 0; i < 16; i++) { uint8_t nb = (uint8_t)((p[i] >> 7) & 1); q[i] = (uint8_t)((p[i] << 1) | carry); carry = nb; }
        q[0] ^= (uint8_t)(0x87 & (0 - (unsigned)carry));              // carry out of the top bit: no branch on it
    }
}

void xts_init(Xts* x, const uint8_t key[32]) {
    uint32_t rk[44];
    aes128_expand_key(rk, key);
    for (int r = 0; r < 11; r++) for (int b = 0; b < 16; b++) {
        uint8_t kb = (uint8_t)(rk[4 * r + (b >> 2)] >> (8 * (b & 3)));
        for (int k = 0; k < 8; k++) x->rkm[r * 128 + b * 8 + k] = 0u - (u32)((kb >> k) & 1u);
    }
    aes128_expand_key(x->rk2, key + 16);
    zero(rk, sizeof(rk));
}
void xts_wipe(Xts* x) { zero(x, sizeof(*x)); }

void xts_encrypt_sector(const Xts* x, uint64_t unit, const uint8_t in[512], uint8_t out[512]) {
    uint8_t T[512], buf[512]; u32 st[128];
    make_tweaks(x, unit, T);
    for (int i = 0; i < 512; i++) buf[i] = in[i] ^ T[i];
    to_slices(buf, st); encrypt32(x, st); from_slices(st, buf);
    for (int i = 0; i < 512; i++) out[i] = buf[i] ^ T[i];
    zero(st, sizeof(st)); zero(buf, sizeof(buf));
}
void xts_decrypt_sector(const Xts* x, uint64_t unit, const uint8_t in[512], uint8_t out[512]) {
    uint8_t T[512], buf[512]; u32 st[128];
    make_tweaks(x, unit, T);
    for (int i = 0; i < 512; i++) buf[i] = in[i] ^ T[i];
    to_slices(buf, st); decrypt32(x, st); from_slices(st, buf);
    for (int i = 0; i < 512; i++) out[i] = buf[i] ^ T[i];
    zero(st, sizeof(st)); zero(buf, sizeof(buf));
}
