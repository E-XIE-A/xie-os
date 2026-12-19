// gfx_tls_prim.cpp - SHA-256/384, HMAC, HKDF, big numbers, RSA and ECDSA signature checking. See gfx_tls.h.
//
// This code is only used to CHECK signatures made by other people, so it never touches a secret key. It was tested against OpenSSL
// (tools/tls_prim_test.py). The big number code is simple "schoolbook + Montgomery" and not the fastest, but a certificate chain
// is only a handful of operations (about a tenth of a second on this PC in QEMU).
#include "gfx_tls.h"

static const uint32_t K256[64] = {
    0x428a2f98u,
    0x71374491u,
    0xb5c0fbcfu,
    0xe9b5dba5u,
    0x3956c25bu,
    0x59f111f1u,
    0x923f82a4u,
    0xab1c5ed5u,
    0xd807aa98u,
    0x12835b01u,
    0x243185beu,
    0x550c7dc3u,
    0x72be5d74u,
    0x80deb1feu,
    0x9bdc06a7u,
    0xc19bf174u,
    0xe49b69c1u,
    0xefbe4786u,
    0x0fc19dc6u,
    0x240ca1ccu,
    0x2de92c6fu,
    0x4a7484aau,
    0x5cb0a9dcu,
    0x76f988dau,
    0x983e5152u,
    0xa831c66du,
    0xb00327c8u,
    0xbf597fc7u,
    0xc6e00bf3u,
    0xd5a79147u,
    0x06ca6351u,
    0x14292967u,
    0x27b70a85u,
    0x2e1b2138u,
    0x4d2c6dfcu,
    0x53380d13u,
    0x650a7354u,
    0x766a0abbu,
    0x81c2c92eu,
    0x92722c85u,
    0xa2bfe8a1u,
    0xa81a664bu,
    0xc24b8b70u,
    0xc76c51a3u,
    0xd192e819u,
    0xd6990624u,
    0xf40e3585u,
    0x106aa070u,
    0x19a4c116u,
    0x1e376c08u,
    0x2748774cu,
    0x34b0bcb5u,
    0x391c0cb3u,
    0x4ed8aa4au,
    0x5b9cca4fu,
    0x682e6ff3u,
    0x748f82eeu,
    0x78a5636fu,
    0x84c87814u,
    0x8cc70208u,
    0x90befffau,
    0xa4506cebu,
    0xbef9a3f7u,
    0xc67178f2u
};
static const uint64_t K512[80] = {
    0x428a2f98d728ae22ull,
    0x7137449123ef65cdull,
    0xb5c0fbcfec4d3b2full,
    0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull,
    0x59f111f1b605d019ull,
    0x923f82a4af194f9bull,
    0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull,
    0x12835b0145706fbeull,
    0x243185be4ee4b28cull,
    0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full,
    0x80deb1fe3b1696b1ull,
    0x9bdc06a725c71235ull,
    0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull,
    0xefbe4786384f25e3ull,
    0x0fc19dc68b8cd5b5ull,
    0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull,
    0x4a7484aa6ea6e483ull,
    0x5cb0a9dcbd41fbd4ull,
    0x76f988da831153b5ull,
    0x983e5152ee66dfabull,
    0xa831c66d2db43210ull,
    0xb00327c898fb213full,
    0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull,
    0xd5a79147930aa725ull,
    0x06ca6351e003826full,
    0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull,
    0x2e1b21385c26c926ull,
    0x4d2c6dfc5ac42aedull,
    0x53380d139d95b3dfull,
    0x650a73548baf63deull,
    0x766a0abb3c77b2a8ull,
    0x81c2c92e47edaee6ull,
    0x92722c851482353bull,
    0xa2bfe8a14cf10364ull,
    0xa81a664bbc423001ull,
    0xc24b8b70d0f89791ull,
    0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull,
    0xd69906245565a910ull,
    0xf40e35855771202aull,
    0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull,
    0x1e376c085141ab53ull,
    0x2748774cdf8eeb99ull,
    0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull,
    0x4ed8aa4ae3418acbull,
    0x5b9cca4f7763e373ull,
    0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull,
    0x78a5636f43172f60ull,
    0x84c87814a1f0ab72ull,
    0x8cc702081a6439ecull,
    0x90befffa23631e28ull,
    0xa4506cebde82bde9ull,
    0xbef9a3f7b2c67915ull,
    0xc67178f2e372532bull,
    0xca273eceea26619cull,
    0xd186b8c721c0c207ull,
    0xeada7dd6cde0eb1eull,
    0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull,
    0x0a637dc5a2c898a6ull,
    0x113f9804bef90daeull,
    0x1b710b35131c471bull,
    0x28db77f523047d84ull,
    0x32caab7b40c72493ull,
    0x3c9ebe0a15c9bebcull,
    0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull,
    0x597f299cfc657e2aull,
    0x5fcb6fab3ad6faecull,
    0x6c44198c4a475817ull
};
static const uint32_t IV256[8] = {
    0x6a09e667u,
    0xbb67ae85u,
    0x3c6ef372u,
    0xa54ff53au,
    0x510e527fu,
    0x9b05688cu,
    0x1f83d9abu,
    0x5be0cd19u
};
static const uint64_t IV384[8] = {
    0xcbbb9d5dc1059ed8ull,
    0x629a292a367cd507ull,
    0x9159015a3070dd17ull,
    0x152fecd8f70e5939ull,
    0x67332667ffc00b31ull,
    0x8eb44a8768581511ull,
    0xdb0c2e0d64f98fa7ull,
    0x47b5481dbefa4fa4ull
};

// ================================================================================================================
// small helpers (no C library needed)
// ================================================================================================================
static void mcopy(void* d, const void* s, size_t n) { uint8_t* a = (uint8_t*)d; const uint8_t* b = (const uint8_t*)s; while (n--) *a++ = *b++; }
static void mzero(void* d, size_t n) { uint8_t* a = (uint8_t*)d; while (n--) *a++ = 0; }
static inline uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static inline uint64_t ror64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

// ================================================================================================================
// SHA-256 and SHA-384 (FIPS 180-4)
// ================================================================================================================
static void sha256_block(uint64_t* hh, const uint8_t* p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) | ((uint32_t)p[i*4+2] << 8) | p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i-15], 7) ^ ror32(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = ror32(w[i-2], 17) ^ ror32(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a = (uint32_t)hh[0]; b = (uint32_t)hh[1]; c = (uint32_t)hh[2]; d = (uint32_t)hh[3];
    e = (uint32_t)hh[4]; f = (uint32_t)hh[5]; g = (uint32_t)hh[6]; h = (uint32_t)hh[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25), ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22), mj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    hh[0] += a; hh[1] += b; hh[2] += c; hh[3] += d; hh[4] += e; hh[5] += f; hh[6] += g; hh[7] += h;
    for (int i = 0; i < 8; i++) hh[i] &= 0xFFFFFFFFu;
}
static void sha512_block(uint64_t* hh, const uint8_t* p) {
    uint64_t w[80], v[8];
    for (int i = 0; i < 16; i++) { uint64_t x = 0; for (int k = 0; k < 8; k++) x = (x << 8) | p[i*8+k]; w[i] = x; }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = ror64(w[i-15], 1) ^ ror64(w[i-15], 8) ^ (w[i-15] >> 7);
        uint64_t s1 = ror64(w[i-2], 19) ^ ror64(w[i-2], 61) ^ (w[i-2] >> 6);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    for (int i = 0; i < 8; i++) v[i] = hh[i];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = ror64(v[4], 14) ^ ror64(v[4], 18) ^ ror64(v[4], 41), ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint64_t t1 = v[7] + S1 + ch + K512[i] + w[i];
        uint64_t S0 = ror64(v[0], 28) ^ ror64(v[0], 34) ^ ror64(v[0], 39), mj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        uint64_t t2 = S0 + mj;
        v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) hh[i] += v[i];
}
unsigned int tls_hash_len(int alg) { return alg == TLS_SHA384 ? 48 : 32; }
void tls_hash_init(TlsHash* c, int alg) {
    c->alg = alg; c->total = 0; c->fill = 0;
    if (alg == TLS_SHA384) { c->len = 48; c->block = 128; for (int i = 0; i < 8; i++) c->h[i] = IV384[i]; }
    else { c->alg = TLS_SHA256; c->len = 32; c->block = 64; for (int i = 0; i < 8; i++) c->h[i] = IV256[i]; }
}
static void hash_block(TlsHash* c, const uint8_t* p) { if (c->alg == TLS_SHA384) sha512_block(c->h, p); else sha256_block(c->h, p); }
void tls_hash_update(TlsHash* c, const void* data, size_t n) {
    const uint8_t* p = (const uint8_t*)data;
    c->total += n;
    while (n) {
        size_t take = c->block - c->fill; if (take > n) take = n;
        mcopy(c->buf + c->fill, p, take);
        c->fill += (unsigned int)take; p += take; n -= take;
        if (c->fill == c->block) { hash_block(c, c->buf); c->fill = 0; }
    }
}
void tls_hash_final(TlsHash* c, uint8_t* out) {
    uint64_t bits = c->total * 8;
    uint8_t pad[128 + 16]; unsigned int lenbytes = c->block == 128 ? 16 : 8;
    unsigned int padlen = c->block - ((unsigned int)c->total & (c->block - 1));        // (block sizes are powers of two: no 64-bit division needed)
    if (padlen < 1 + lenbytes) padlen += c->block;
    mzero(pad, sizeof(pad)); pad[0] = 0x80;
    for (int i = 0; i < 8; i++) pad[padlen - 1 - i] = (uint8_t)(bits >> (8 * i));       // upper length bytes stay 0
    tls_hash_update(c, pad, padlen);
    if (c->alg == TLS_SHA384) { for (unsigned int i = 0; i < 48; i++) out[i] = (uint8_t)(c->h[i / 8] >> (56 - 8 * (i % 8))); }
    else { for (unsigned int i = 0; i < 32; i++) out[i] = (uint8_t)(c->h[i / 4] >> (24 - 8 * (i % 4))); }
}
void tls_hash_copy_final(const TlsHash* c, uint8_t* out) { TlsHash t = *c; tls_hash_final(&t, out); }
void tls_hash_once(int alg, uint8_t* out, const void* data, size_t n) { TlsHash c; tls_hash_init(&c, alg); tls_hash_update(&c, data, n); tls_hash_final(&c, out); }

// ================================================================================================================
// HMAC and HKDF
// ================================================================================================================
void tls_hmac(int alg, uint8_t* out, const void* key, size_t klen, const void* data, size_t dlen) {
    TlsHash c; tls_hash_init(&c, alg);
    uint8_t k[128], ipad[128], opad[128], inner[48];
    mzero(k, sizeof(k));
    if (klen > c.block) tls_hash_once(alg, k, key, klen); else mcopy(k, key, klen);
    for (unsigned int i = 0; i < c.block; i++) { ipad[i] = k[i] ^ 0x36; opad[i] = k[i] ^ 0x5c; }
    tls_hash_update(&c, ipad, c.block); tls_hash_update(&c, data, dlen); tls_hash_final(&c, inner);
    tls_hash_init(&c, alg); tls_hash_update(&c, opad, c.block); tls_hash_update(&c, inner, c.len); tls_hash_final(&c, out);
    crypto_secure_wipe(k, sizeof(k));
}
void tls_hkdf_extract(int alg, uint8_t* prk, const void* salt, size_t slen, const void* ikm, size_t ilen) {
    uint8_t zeros[48]; mzero(zeros, sizeof(zeros));
    if (!salt || slen == 0) { salt = zeros; slen = tls_hash_len(alg); }
    tls_hmac(alg, prk, salt, slen, ikm, ilen);
}
void tls_hkdf_expand(int alg, uint8_t* okm, size_t olen, const uint8_t* prk, const void* info, size_t ilen) {
    unsigned int hl = tls_hash_len(alg);
    uint8_t t[48], msg[48 + 256 + 1]; size_t tl = 0;
    if (ilen > 256) ilen = 256;
    for (unsigned int ctr = 1; olen; ctr++) {
        mcopy(msg, t, tl); mcopy(msg + tl, info, ilen); msg[tl + ilen] = (uint8_t)ctr;
        tls_hmac(alg, t, prk, hl, msg, tl + ilen + 1); tl = hl;
        size_t take = olen < hl ? olen : hl;
        mcopy(okm, t, take); okm += take; olen -= take;
    }
}
void tls_expand_label(int alg, uint8_t* out, size_t olen, const uint8_t* secret, const char* label, const void* ctx, size_t clen) {
    uint8_t info[2 + 1 + 6 + 32 + 1 + 64]; size_t p = 0, ll = 0;
    while (label[ll]) ll++;
    if (ll > 32) ll = 32;
    if (clen > 64) clen = 64;
    info[p++] = (uint8_t)(olen >> 8); info[p++] = (uint8_t)olen;
    info[p++] = (uint8_t)(6 + ll); mcopy(info + p, "tls13 ", 6); p += 6; mcopy(info + p, label, ll); p += ll;
    info[p++] = (uint8_t)clen; mcopy(info + p, ctx, clen); p += clen;
    tls_hkdf_expand(alg, out, olen, secret, info, p);
}

// ================================================================================================================
// big numbers: little-endian arrays of 32 bit limbs, and Montgomery multiplication (modulus must be odd)
// ================================================================================================================
#define MAXL 130                       // 4160 bits: enough for RSA-4096
struct Mont { int n; uint32_t mod[MAXL]; uint32_t r2[MAXL]; uint32_t one[MAXL]; uint32_t n0; };

static int bn_cmp(const uint32_t* a, const uint32_t* b, int n) { for (int i = n - 1; i >= 0; i--) { if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1; } return 0; }
static uint32_t bn_sub(uint32_t* r, const uint32_t* a, const uint32_t* b, int n) {        // returns borrow
    uint64_t br = 0;
    for (int i = 0; i < n; i++) { uint64_t d = (uint64_t)a[i] - b[i] - br; r[i] = (uint32_t)d; br = (d >> 32) & 1; }
    return (uint32_t)br;
}
static uint32_t bn_add(uint32_t* r, const uint32_t* a, const uint32_t* b, int n) {        // returns carry
    uint64_t c = 0;
    for (int i = 0; i < n; i++) { uint64_t s = (uint64_t)a[i] + b[i] + c; r[i] = (uint32_t)s; c = s >> 32; }
    return (uint32_t)c;
}
static int bn_is_zero(const uint32_t* a, int n) { uint32_t x = 0; for (int i = 0; i < n; i++) x |= a[i]; return x == 0; }
static void bn_from_be(uint32_t* r, int n, const uint8_t* p, int len) {                   // big-endian bytes -> n limbs (extra high bytes must be 0)
    mzero(r, n * 4);
    for (int i = 0; i < len; i++) { int bit = (len - 1 - i); if (bit / 4 < n) r[bit / 4] |= (uint32_t)p[i] << (8 * (bit % 4)); }
}
static void bn_to_be(uint8_t* out, int len, const uint32_t* a, int n) {
    for (int i = 0; i < len; i++) { int bit = len - 1 - i; out[i] = (bit / 4 < n) ? (uint8_t)(a[bit / 4] >> (8 * (bit % 4))) : 0; }
}

static bool mont_init(Mont* m, const uint8_t* mod_be, int len) {
    while (len > 0 && *mod_be == 0) { mod_be++; len--; }
    if (len <= 0 || len > (MAXL - 2) * 4 || !(mod_be[len - 1] & 1)) return false;           // must be odd
    int n = (len + 3) / 4;
    m->n = n; bn_from_be(m->mod, n, mod_be, len);
    if (m->mod[n - 1] == 0 || (n == 1 && m->mod[0] < 3)) return false;
    uint32_t inv = m->mod[0];                                                                // Newton: inv = mod^-1 mod 2^32
    for (int i = 0; i < 5; i++) inv *= 2 - m->mod[0] * inv;
    m->n0 = 0u - inv;
    // R mod m and R^2 mod m by repeated doubling (R = 2^(32 n))
    uint32_t x[MAXL]; mzero(x, sizeof(x)); x[0] = 1;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 32 * n; i++) {
            uint32_t carry = 0;
            for (int j = 0; j < n; j++) { uint32_t nc = x[j] >> 31; x[j] = (x[j] << 1) | carry; carry = nc; }
            if (carry || bn_cmp(x, m->mod, n) >= 0) bn_sub(x, x, m->mod, n);
        }
        if (pass == 0) mcopy(m->one, x, n * 4);
    }
    mcopy(m->r2, x, n * 4);
    return true;
}
// r = a * b / R mod m   (a, b < m)
static void mmul(uint32_t* r, const uint32_t* a, const uint32_t* b, const Mont* m) {
    int n = m->n; uint32_t t[MAXL + 2]; mzero(t, (n + 2) * 4);
    for (int i = 0; i < n; i++) {
        uint64_t c = 0, s;
        for (int j = 0; j < n; j++) { s = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + c; t[j] = (uint32_t)s; c = s >> 32; }
        s = (uint64_t)t[n] + c; t[n] = (uint32_t)s; t[n + 1] = (uint32_t)(s >> 32);
        uint32_t q = t[0] * m->n0;
        s = (uint64_t)t[0] + (uint64_t)q * m->mod[0]; c = s >> 32;
        for (int j = 1; j < n; j++) { s = (uint64_t)t[j] + (uint64_t)q * m->mod[j] + c; t[j - 1] = (uint32_t)s; c = s >> 32; }
        s = (uint64_t)t[n] + c; t[n - 1] = (uint32_t)s; t[n] = t[n + 1] + (uint32_t)(s >> 32);
    }
    if (t[n] || bn_cmp(t, m->mod, n) >= 0) bn_sub(t, t, m->mod, n);
    mcopy(r, t, n * 4);
}
static void m_add(uint32_t* r, const uint32_t* a, const uint32_t* b, const Mont* m) {
    uint32_t c = bn_add(r, a, b, m->n);
    if (c || bn_cmp(r, m->mod, m->n) >= 0) bn_sub(r, r, m->mod, m->n);
}
static void m_sub(uint32_t* r, const uint32_t* a, const uint32_t* b, const Mont* m) {
    if (bn_sub(r, a, b, m->n)) bn_add(r, r, m->mod, m->n);
}
static void to_mont(uint32_t* r, const uint32_t* a, const Mont* m) { mmul(r, a, m->r2, m); }
static void from_mont(uint32_t* r, const uint32_t* a, const Mont* m) { uint32_t one[MAXL]; mzero(one, sizeof(one)); one[0] = 1; mmul(r, a, one, m); }
// r = base^e (all in Montgomery form for base/result). e is given as limbs.
static void mont_pow(uint32_t* r, const uint32_t* base, const uint32_t* e, int elimbs, const Mont* m) {
    uint32_t x[MAXL]; mcopy(x, m->one, m->n * 4);
    for (int i = elimbs * 32 - 1; i >= 0; i--) {
        mmul(x, x, x, m);
        if ((e[i / 32] >> (i % 32)) & 1) mmul(x, x, base, m);
    }
    mcopy(r, x, m->n * 4);
}

// ================================================================================================================
// RSA (public operation only)
// ================================================================================================================
// s^e mod n -> em (big-endian, nlen bytes). Returns 0 on success.
static int rsa_public(const uint8_t* n, int nlen, const uint8_t* e, int elen, const uint8_t* sig, int siglen, uint8_t* em, int* emlen) {
    Mont m;
    while (nlen > 0 && *n == 0) { n++; nlen--; }
    if (nlen < 64 || nlen > 512 || siglen != nlen) return -1;                               // 512 bit minimum, 4096 bit maximum
    while (elen > 0 && *e == 0) { e++; elen--; }
    if (elen < 1 || elen > 4) return -2;                                                    // public exponents are small (usually 65537)
    if (!mont_init(&m, n, nlen)) return -3;
    uint32_t s[MAXL], x[MAXL], ex[1] = {0};
    for (int i = 0; i < elen; i++) ex[0] = (ex[0] << 8) | e[i];
    if (ex[0] < 3 || !(ex[0] & 1)) return -4;
    bn_from_be(s, m.n, sig, siglen);
    if (bn_cmp(s, m.mod, m.n) >= 0) return -5;
    to_mont(x, s, &m);
    mont_pow(x, x, ex, 1, &m);
    from_mont(x, x, &m);
    bn_to_be(em, nlen, x, m.n);
    *emlen = nlen;
    return 0;
}
static const uint8_t DI_SHA256[19] = {0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20};
static const uint8_t DI_SHA384[19] = {0x30,0x41,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02,0x05,0x00,0x04,0x30};
int tls_rsa_pkcs1_verify(const uint8_t* n, int nlen, const uint8_t* e, int elen, int hashalg, const uint8_t* digest, const uint8_t* sig, int siglen) {
    uint8_t em[512]; int emlen = 0;
    int rc = rsa_public(n, nlen, e, elen, sig, siglen, em, &emlen);
    if (rc) return rc;
    unsigned int hl = tls_hash_len(hashalg);
    const uint8_t* di = hashalg == TLS_SHA384 ? DI_SHA384 : DI_SHA256;
    // expected: 00 01 FF..FF 00 || DigestInfo || digest   (compare the whole block, so nothing can hide in the padding)
    int tlen = 19 + (int)hl;
    if (emlen < tlen + 11) return -6;
    int pad = emlen - tlen - 3;
    int bad = em[0] != 0x00 || em[1] != 0x01 || em[2 + pad] != 0x00;
    for (int i = 0; i < pad; i++) bad |= em[2 + i] != 0xFF;
    for (int i = 0; i < 19; i++) bad |= em[3 + pad + i] != di[i];
    bad |= !crypto_equal(em + 3 + pad + 19, digest, hl) ? 1 : 0;
    return bad ? -7 : 0;
}
static void mgf1(int alg, uint8_t* out, size_t olen, const uint8_t* seed, size_t slen) {
    uint8_t buf[64 + 4], h[48]; unsigned int hl = tls_hash_len(alg);
    for (uint32_t ctr = 0; olen; ctr++) {
        mcopy(buf, seed, slen); buf[slen] = (uint8_t)(ctr >> 24); buf[slen+1] = (uint8_t)(ctr >> 16); buf[slen+2] = (uint8_t)(ctr >> 8); buf[slen+3] = (uint8_t)ctr;
        tls_hash_once(alg, h, buf, slen + 4);
        size_t take = olen < hl ? olen : hl; mcopy(out, h, take); out += take; olen -= take;
    }
}
// RSASSA-PSS with MGF1 using the same hash, salt length = hash length (what TLS 1.3 requires)
int tls_rsa_pss_verify(const uint8_t* n, int nlen, const uint8_t* e, int elen, int hashalg, const uint8_t* digest, const uint8_t* sig, int siglen) {
    uint8_t em[512]; int emlen = 0;
    int rc = rsa_public(n, nlen, e, elen, sig, siglen, em, &emlen);
    if (rc) return rc;
    unsigned int hl = tls_hash_len(hashalg);
    while (nlen > 0 && *n == 0) { n++; nlen--; }
    int modbits = nlen * 8; { uint8_t t = n[0]; int b = 8; while (b > 0 && !(t & 0x80)) { t <<= 1; b--; } modbits = (nlen - 1) * 8 + b; }
    int embits = modbits - 1;
    uint8_t* p = em; int len = emlen;
    if (embits % 8 == 0) { p++; len--; }                                                    // the top byte is not part of EM then
    if (len < (int)(2 * hl + 2) || p[len - 1] != 0xBC) return -6;
    int dblen = len - (int)hl - 1;
    const uint8_t* H = p + dblen;
    int topbits = 8 * len - embits; if (embits % 8 == 0) topbits = 0;
    if (p[0] & (0xFF << (8 - topbits)) & 0xFF) return -7;
    uint8_t db[512]; mgf1(hashalg, db, dblen, H, hl);
    for (int i = 0; i < dblen; i++) db[i] ^= p[i];
    if (topbits) db[0] &= (uint8_t)(0xFF >> topbits);
    int sl = dblen - (int)hl - 1;                                                           // salt length must be hl
    if (sl < 0) return -8;
    int pad = dblen - (int)hl - 1;
    for (int i = 0; i < pad; i++) if (db[i]) return -9;
    if (db[pad] != 0x01) return -10;
    // (the 0x01 must sit exactly hl bytes before the end: that pins the salt length to the hash length, as TLS 1.3 requires)
    uint8_t mp[8 + 48 + 48], h2[48];
    mzero(mp, 8); mcopy(mp + 8, digest, hl); mcopy(mp + 8 + hl, db + dblen - hl, hl);
    tls_hash_once(hashalg, h2, mp, 8 + 2 * hl);
    return crypto_equal(h2, H, hl) ? 0 : -12;
}

// ================================================================================================================
// ECDSA P-256 and P-384 (signature checking only)
// ================================================================================================================
struct Curve {
    int bytes, limbs;
    const char* p; const char* n; const char* b; const char* gx; const char* gy;
};
static const Curve P256 = { 32, 8,
    "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff",
    "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551",
    "5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b",
    "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296",
    "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5" };
static const Curve P384 = { 48, 12,
    "fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffeffffffff0000000000000000ffffffff",
    "ffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf581a0db248b0a77aecec196accc52973",
    "b3312fa7e23ee7e4988e056be3f82d19181d9c6efe8141120314088f5013875ac656398d8a2ed19d2a85c8edd3ec2aef",
    "aa87ca22be8b05378eb1c71ef320ad746e1d3b628ba79b9859f741e082542a385502f25dbf55296c3a545e3872760ab7",
    "3617de4a96262c6f5d9e98bf9292dc29f8f41dbd289a147ce9da3113b5f0b8c00a60b1ce1d7e819d7a431d7c90ea0e5f" };

static void hex_be(uint8_t* out, const char* h, int bytes) {
    for (int i = 0; i < bytes; i++) {
        int v = 0;
        for (int k = 0; k < 2; k++) { char c = h[i * 2 + k]; v = v * 16 + (c <= '9' ? c - '0' : c - 'a' + 10); }
        out[i] = (uint8_t)v;
    }
}
struct Pt { uint32_t x[12], y[12], z[12]; };                      // Jacobian, all in Montgomery form; z == 0 means "infinity"
struct Ec { Mont f; int n; uint32_t b[12]; };

static void ec_dbl(Pt* r, const Pt* p, const Ec* c) {
    const Mont* m = &c->f; int n = c->n;
    if (bn_is_zero(p->z, n) || bn_is_zero(p->y, n)) { mzero(r, sizeof(*r)); return; }
    uint32_t delta[12], gamma[12], beta[12], alpha[12], t1[12], t2[12], x3[12], y3[12], z3[12];
    mmul(delta, p->z, p->z, m); mmul(gamma, p->y, p->y, m); mmul(beta, p->x, gamma, m);
    m_sub(t1, p->x, delta, m); m_add(t2, p->x, delta, m); mmul(t1, t1, t2, m);
    m_add(alpha, t1, t1, m); m_add(alpha, alpha, t1, m);                                    // alpha = 3 (x - delta)(x + delta)
    mmul(x3, alpha, alpha, m);
    m_add(t1, beta, beta, m); m_add(t1, t1, t1, m); m_add(t2, t1, t1, m);                    // t1 = 4 beta, t2 = 8 beta
    m_sub(x3, x3, t2, m);
    m_add(z3, p->y, p->z, m); mmul(z3, z3, z3, m); m_sub(z3, z3, gamma, m); m_sub(z3, z3, delta, m);
    m_sub(t1, t1, x3, m); mmul(y3, alpha, t1, m);
    mmul(t2, gamma, gamma, m); m_add(t2, t2, t2, m); m_add(t2, t2, t2, m); m_add(t2, t2, t2, m);     // 8 gamma^2
    m_sub(y3, y3, t2, m);
    mcopy(r->x, x3, n * 4); mcopy(r->y, y3, n * 4); mcopy(r->z, z3, n * 4);
}
static void ec_add(Pt* r, const Pt* p, const Pt* q, const Ec* c) {
    const Mont* m = &c->f; int n = c->n;
    if (bn_is_zero(p->z, n)) { *r = *q; return; }
    if (bn_is_zero(q->z, n)) { *r = *p; return; }
    uint32_t z1z1[12], z2z2[12], u1[12], u2[12], s1[12], s2[12], h[12], i[12], j[12], rr[12], v[12], t[12], x3[12], y3[12], z3[12];
    mmul(z1z1, p->z, p->z, m); mmul(z2z2, q->z, q->z, m);
    mmul(u1, p->x, z2z2, m); mmul(u2, q->x, z1z1, m);
    mmul(s1, p->y, q->z, m); mmul(s1, s1, z2z2, m);
    mmul(s2, q->y, p->z, m); mmul(s2, s2, z1z1, m);
    m_sub(h, u2, u1, m); m_sub(rr, s2, s1, m); m_add(rr, rr, rr, m);
    if (bn_is_zero(h, n)) {
        if (bn_is_zero(rr, n)) { ec_dbl(r, p, c); return; }
        mzero(r, sizeof(*r)); return;                                                       // P + (-P)
    }
    m_add(i, h, h, m); mmul(i, i, i, m); mmul(j, h, i, m); mmul(v, u1, i, m);
    mmul(x3, rr, rr, m); m_sub(x3, x3, j, m); m_sub(x3, x3, v, m); m_sub(x3, x3, v, m);
    m_sub(t, v, x3, m); mmul(y3, rr, t, m); mmul(t, s1, j, m); m_add(t, t, t, m); m_sub(y3, y3, t, m);
    m_add(z3, p->z, q->z, m); mmul(z3, z3, z3, m); m_sub(z3, z3, z1z1, m); m_sub(z3, z3, z2z2, m); mmul(z3, z3, h, m);
    mcopy(r->x, x3, n * 4); mcopy(r->y, y3, n * 4); mcopy(r->z, z3, n * 4);
}

int tls_ecdsa_verify(int curve, const uint8_t* pub, int publen, const uint8_t* digest, int dlen,
                     const uint8_t* r, int rlen, const uint8_t* s, int slen) {
    const Curve* C = curve == 384 ? &P384 : &P256;
    if (curve != 256 && curve != 384) return -1;
    int cb = C->bytes, n = C->limbs;
    if (publen != 1 + 2 * cb || pub[0] != 4) return -2;
    uint8_t tmp[48];
    Ec ec; ec.n = n;
    hex_be(tmp, C->p, cb); if (!mont_init(&ec.f, tmp, cb)) return -3;
    Mont mn; hex_be(tmp, C->n, cb); if (!mont_init(&mn, tmp, cb)) return -3;
    // r, s must be in 1 .. n-1
    while (rlen > 0 && *r == 0) { r++; rlen--; } while (slen > 0 && *s == 0) { s++; slen--; }
    if (rlen == 0 || slen == 0 || rlen > cb || slen > cb) return -4;
    uint32_t rv[12], sv[12];
    bn_from_be(rv, n, r, rlen); bn_from_be(sv, n, s, slen);
    if (bn_cmp(rv, mn.mod, n) >= 0 || bn_cmp(sv, mn.mod, n) >= 0) return -4;
    // the public key: coordinates < p and on the curve y^2 = x^3 - 3x + b
    uint32_t qx[12], qy[12], bb[12];
    bn_from_be(qx, n, pub + 1, cb); bn_from_be(qy, n, pub + 1 + cb, cb);
    if (bn_cmp(qx, ec.f.mod, n) >= 0 || bn_cmp(qy, ec.f.mod, n) >= 0) return -5;
    hex_be(tmp, C->b, cb); bn_from_be(bb, n, tmp, cb); to_mont(ec.b, bb, &ec.f);
    Pt Q, G, GQ, R;
    to_mont(Q.x, qx, &ec.f); to_mont(Q.y, qy, &ec.f); mcopy(Q.z, ec.f.one, n * 4);
    {
        uint32_t l[12], rr[12], t[12];
        mmul(l, Q.y, Q.y, &ec.f);
        mmul(t, Q.x, Q.x, &ec.f); mmul(t, t, Q.x, &ec.f);
        m_sub(rr, t, Q.x, &ec.f); m_sub(rr, rr, Q.x, &ec.f); m_sub(rr, rr, Q.x, &ec.f); m_add(rr, rr, ec.b, &ec.f);
        if (bn_cmp(l, rr, n) != 0) return -6;
    }
    hex_be(tmp, C->gx, cb); bn_from_be(qx, n, tmp, cb); to_mont(G.x, qx, &ec.f);
    hex_be(tmp, C->gy, cb); bn_from_be(qy, n, tmp, cb); to_mont(G.y, qy, &ec.f); mcopy(G.z, ec.f.one, n * 4);
    // e = leftmost bits of the digest (as an integer), reduced once mod n
    uint32_t e[12]; int use = dlen > cb ? cb : dlen;
    bn_from_be(e, n, digest, use);
    if (bn_cmp(e, mn.mod, n) >= 0) bn_sub(e, e, mn.mod, n);
    // w = s^-1 mod n, u1 = e w, u2 = r w
    uint32_t sm[12], w[12], nm2[12], u1[12], u2[12], two[12];
    mzero(two, sizeof(two)); two[0] = 2;
    bn_sub(nm2, mn.mod, two, n);
    to_mont(sm, sv, &mn); mont_pow(w, sm, nm2, n, &mn);                                      // w is in Montgomery form
    mmul(u1, e, w, &mn); mmul(u2, rv, w, &mn);                                               // plain numbers again
    ec_add(&GQ, &G, &Q, &ec);
    mzero(&R, sizeof(R));
    for (int i = n * 32 - 1; i >= 0; i--) {
        ec_dbl(&R, &R, &ec);
        int b1 = (u1[i / 32] >> (i % 32)) & 1, b2 = (u2[i / 32] >> (i % 32)) & 1;
        if (b1 && b2) ec_add(&R, &R, &GQ, &ec);
        else if (b1) ec_add(&R, &R, &G, &ec);
        else if (b2) ec_add(&R, &R, &Q, &ec);
    }
    if (bn_is_zero(R.z, n)) return -7;
    uint32_t zi[12], pm2[12], x[12];
    bn_sub(pm2, ec.f.mod, two, n);
    mont_pow(zi, R.z, pm2, n, &ec.f);
    mmul(zi, zi, zi, &ec.f); mmul(x, R.x, zi, &ec.f);
    from_mont(x, x, &ec.f);
    if (bn_cmp(x, mn.mod, n) >= 0) bn_sub(x, x, mn.mod, n);
    return bn_cmp(x, rv, n) == 0 ? 0 : -8;
}
