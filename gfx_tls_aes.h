// gfx_tls_aes.h - AES-128-GCM (NIST SP 800-38D) for TLS 1.3's TLS_AES_128_GCM_SHA256 suite. Written for XIE, no tables:
// the S-box is computed with arithmetic (no memory lookups that depend on secret data), so nothing about the key leaks through
// the CPU cache. It is slower than table code, but a page is only a few records.
#ifndef GFX_TLS_AES_H
#define GFX_TLS_AES_H
#include <stdint.h>

struct AesGcm {
    uint32_t rk[44];        // the 11 round keys (4 words each)
    uint32_t h[4];          // GHASH key = AES(key, 0), as four big-endian words (h[0] = first 4 bytes)
};

void aesgcm_init(AesGcm* g, const uint8_t key[16]);
// out[len] = encrypted plain[len]; tag[16] covers aad and the ciphertext. out may equal plain.
void aesgcm_seal(const AesGcm* g, const uint8_t nonce[12], const uint8_t* aad, int aadlen, const uint8_t* plain, int len, uint8_t* out, uint8_t tag[16]);
// checks the tag FIRST; only then decrypts ct[len] -> out[len]. Returns 0 = ok, -1 = bad tag (out untouched).
int aesgcm_open(const AesGcm* g, const uint8_t nonce[12], const uint8_t* aad, int aadlen, const uint8_t* ct, int len, const uint8_t tag[16], uint8_t* out);
void aesgcm_wipe(AesGcm* g);
// round keys (11 x 4 words, column words little endian) and one block encryption; same table-free code as above
void aes128_expand_key(uint32_t rk[44], const uint8_t key[16]);
void aes128_encrypt_block(const uint32_t rk[44], const uint8_t in[16], uint8_t out[16]);
#endif
