// uapp_tls_crypto.cpp - the few functions of gfx_crypto.cpp that TLS needs, for the secure-connection box (ring 3).
// gfx_crypto.cpp itself reads the CPU's timers and ports to make random numbers; a box may not, so here random bytes come from the kernel (UAS_RANDOM).
#include "gfx_crypto.h"
#include "uapp_rt.h"

extern "C" {
void crypto_random(void* buf, size_t n) {
    uint8_t* p = (uint8_t*)buf;
    while (n > 0) {
        size_t k = n > 256 ? 256 : n;
        UA_MAILBOX->a0 = (__INTPTR_TYPE__)p; UA_MAILBOX->a1 = (__INTPTR_TYPE__)k;
        int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_RANDOM), "b"(0) : "memory");
        p += k; n -= k;
    }
}
void crypto_dh_keypair(uint8_t secret[32], uint8_t pub[32]) { crypto_random(secret, 32); crypto_x25519_public_key(pub, secret); }
int crypto_dh_shared(uint8_t shared[32], const uint8_t my_secret[32], const uint8_t their_public[32]) {
    crypto_x25519(shared, my_secret, their_public);
    uint8_t any = 0; for (int i = 0; i < 32; i++) any |= shared[i];
    return any == 0 ? -1 : 0;                                   // an all-zero result means the other side sent a "bad" point
}
int crypto_equal(const void* a, const void* b, size_t n) {
    const uint8_t* x = (const uint8_t*)a; const uint8_t* y = (const uint8_t*)b; uint32_t diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (uint32_t)(x[i] ^ y[i]);
    return (int)(((diff - 1u) >> 31) & 1u);                      // 1 when equal, without a branch on the secret data
}
void crypto_secure_wipe(void* p, size_t n) { crypto_wipe(p, n); }
}
