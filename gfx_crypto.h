// gfx_crypto.h - XIE's small crypto library (a friendly layer on top of Monocypher).
//
// WHAT IS HERE
//   hashing        crypto_hash            BLAKE2b (RFC 7693)
//   encryption     crypto_lock/unlock     XChaCha20-Poly1305 (encrypt + tamper check)
//   key exchange   crypto_dh_*            X25519 (RFC 7748)
//   signatures     crypto_sign*           Ed25519 (RFC 8032)
//   passwords      crypto_password_hash   Argon2id (RFC 9106), uses 8 MB of kernel heap
//   random         crypto_random          ChaCha20 based CSPRNG (read the honest notes in gfx_crypto.cpp!)
//   misc           crypto_equal, crypto_secure_wipe
//   vault          vault_seal/vault_open  "encrypt this buffer with a password" (format: docs/crypto.md)
//   self test      crypto_selftest        official test vectors, used by the terminal command "cryptotest"
//
// GOLDEN RULES (more in docs/crypto.md)
//   * Never invent your own crypto. Only use the functions in this file.
//   * Never use the same (key, nonce) pair twice. Use a fresh random nonce every time.
//   * Never compare secrets with memcmp or ==. Use crypto_equal.
//   * Wipe secrets (keys, passwords) with crypto_secure_wipe as soon as you are done.
//   * Functions that return int: 0 means success, a negative number means failure
//     (except crypto_equal, which returns 1 for "equal").
//
// All functions have plain C linkage, so C++ and C code can both call them.

#ifndef GFX_CRYPTO_H
#define GFX_CRYPTO_H

#include "gfx_monocypher.h"          // also gives us uint8_t, uint32_t, size_t
#include "gfx_monocypher_ed25519.h"  // SHA-512 + the RFC 8032 flavour of Ed25519

#ifdef __cplusplus
extern "C" {
#endif

// ---- sizes (in bytes) ------------------------------------------------------
#define CRYPTO_HASH_BYTES    32   // crypto_hash output
#define CRYPTO_KEY_BYTES     32   // symmetric key
#define CRYPTO_NONCE_BYTES   24   // XChaCha20 nonce
#define CRYPTO_TAG_BYTES     16   // authentication tag added by crypto_lock
#define CRYPTO_DH_BYTES      32   // X25519 secret key, public key and shared secret
#define CRYPTO_SIGN_SECRET   64   // Ed25519 secret key (seed + public key)
#define CRYPTO_SIGN_PUBLIC   32   // Ed25519 public key
#define CRYPTO_SIGN_BYTES    64   // Ed25519 signature
#define CRYPTO_SALT_BYTES    16   // password-hashing salt

// ---- hashing -----------------------------------------------------------------
// BLAKE2b with a 32 byte (256 bit) result.
void crypto_hash(uint8_t out[CRYPTO_HASH_BYTES], const void* data, size_t len);
// Same, but mixes in a secret key: the result is a MAC (proof "someone who knows key made this").
void crypto_hash_keyed(uint8_t out[CRYPTO_HASH_BYTES], const void* key, size_t key_len,
                       const void* data, size_t len);

// ---- constant time helpers ---------------------------------------------------
// Returns 1 if the two byte arrays are equal, else 0. Takes the same time
// whatever the content (so an attacker cannot learn where they differ).
int  crypto_equal(const void* a, const void* b, size_t n);
// Fills memory with zeros in a way the optimiser may not remove.
void crypto_secure_wipe(void* p, size_t n);

// ---- random numbers ----------------------------------------------------------
// Fills buf with n unpredictable bytes. Never fails, never blocks. See the entropy
// notes at the top of gfx_crypto.cpp: inside QEMU the quality depends on the host.
void crypto_random(void* buf, size_t n);
// Mix extra data you have (e.g. file-system timing, a user typed passphrase) into the pool.
void crypto_random_add(const void* data, size_t n);

// Called from interrupt handlers (keyboard = 1, mouse = 2): records the CPU time stamp
// counter so tiny human timing differences feed the pool. Very fast, no locking.
void crypto_entropy_event(unsigned int source);

typedef struct {
    int      rdrand;          // 1 if the CPU has the RDRAND instruction
    int      tsc;             // 1 if the CPU has the RDTSC time-stamp counter
    uint32_t keyboard_events; // key presses seen since boot
    uint32_t mouse_events;    // mouse packets seen since boot
    uint32_t reseeds;         // how many times the generator has been re-seeded
} CryptoEntropyInfo;
void crypto_entropy_info(CryptoEntropyInfo* info);

// ---- authenticated encryption: XChaCha20-Poly1305 -------------------------------
// Encrypts len bytes. out must have room for len + 16 bytes: the encrypted data
// followed by the 16 byte tag. ad is optional "associated data" (e.g. a header) that
// is authenticated but not encrypted (pass 0, 0 if you have none).
// nonce is 24 bytes and MUST be unique for every message under the same key
// (24 random bytes from crypto_random are fine). plain and out may not overlap.
void crypto_lock(uint8_t* out, const uint8_t* plain, size_t len,
                 const uint8_t key[CRYPTO_KEY_BYTES], const uint8_t nonce[CRYPTO_NONCE_BYTES],
                 const uint8_t* ad, size_t ad_len);
// Checks the tag, then decrypts. in has in_len bytes (ciphertext + 16 byte tag);
// plain must have room for in_len - 16 bytes. Returns 0 if the message is genuine,
// -1 if it was changed or the key/nonce/ad is wrong (nothing is written to plain then).
int  crypto_unlock(uint8_t* plain, const uint8_t* in, size_t in_len,
                   const uint8_t key[CRYPTO_KEY_BYTES], const uint8_t nonce[CRYPTO_NONCE_BYTES],
                   const uint8_t* ad, size_t ad_len);

// ---- key exchange: X25519 -----------------------------------------------------
// Makes a fresh random key pair. Send the public key to the other side; keep the secret key secret.
void crypto_dh_keypair(uint8_t secret[CRYPTO_DH_BYTES], uint8_t pub[CRYPTO_DH_BYTES]);
// The raw shared secret (same on both sides). Returns -1 if their key was bogus (result all zero).
// Do NOT use the raw value as a key directly: use crypto_dh_session_key instead.
int  crypto_dh_shared(uint8_t shared[CRYPTO_DH_BYTES], const uint8_t my_secret[CRYPTO_DH_BYTES],
                      const uint8_t their_public[CRYPTO_DH_BYTES]);
// Does crypto_dh_shared and then hashes the result together with both public keys
// (in a fixed order, so both sides get the same 32 byte key). Returns 0 or -1.
int  crypto_dh_session_key(uint8_t key[CRYPTO_KEY_BYTES], const uint8_t my_secret[CRYPTO_DH_BYTES],
                           const uint8_t my_public[CRYPTO_DH_BYTES],
                           const uint8_t their_public[CRYPTO_DH_BYTES]);

// ---- signatures: Ed25519 --------------------------------------------------------
void crypto_sign_keypair(uint8_t secret[CRYPTO_SIGN_SECRET], uint8_t pub[CRYPTO_SIGN_PUBLIC]);
// Same, but from a 32 byte seed you supply (the same seed always gives the same keys).
void crypto_sign_keypair_from_seed(uint8_t secret[CRYPTO_SIGN_SECRET], uint8_t pub[CRYPTO_SIGN_PUBLIC],
                                   const uint8_t seed[32]);
void crypto_sign(uint8_t sig[CRYPTO_SIGN_BYTES], const uint8_t secret[CRYPTO_SIGN_SECRET],
                 const void* msg, size_t len);
// Returns 0 if sig is a valid signature of msg under pub, else -1.
int  crypto_sign_verify(const uint8_t sig[CRYPTO_SIGN_BYTES], const uint8_t pub[CRYPTO_SIGN_PUBLIC],
                        const void* msg, size_t len);

// ---- password hashing: Argon2id --------------------------------------------------
// Default cost: 8 MB of memory, 8 passes (about a second in QEMU). Slow on purpose.
#define CRYPTO_PW_KIB     8192
#define CRYPTO_PW_PASSES  8
// Turns a password + 16 byte salt into a 32 byte key/hash. The work area (kib KiB) is
// taken from the kernel heap (kmalloc) and wiped + freed again. Returns 0, or -1 if
// the heap could not give that much memory. kib must be >= 8, passes >= 1.
int  crypto_password_hash(uint8_t out[32], const void* password, size_t password_len,
                          const uint8_t salt[CRYPTO_SALT_BYTES], uint32_t kib, uint32_t passes);

// ---- the vault: encrypt a buffer with a password ------------------------------------
// File layout (details in docs/crypto.md):
//   "XVLT" | version | kdf | passes | 0 | memory KiB (4, little endian) | salt (16) | nonce (24)   = 52 bytes header
//   ciphertext (same length as the plain data)
//   tag (16)
#define VAULT_HEADER_BYTES 52
#define VAULT_OVERHEAD     68    // header + tag: the sealed size is plain length + 68
#define VAULT_ERR_MEMORY   (-1)  // not enough heap for the password hashing
#define VAULT_ERR_FORMAT   (-2)  // not a vault (bad magic/version/size/parameters)
#define VAULT_ERR_AUTH     (-3)  // wrong password, or the data was damaged/tampered with
// out must have room for len + VAULT_OVERHEAD bytes (must not overlap plain).
// Returns the number of bytes written (len + 68), or a negative VAULT_ERR_* code.
int  vault_seal(const uint8_t* plain, size_t len, const char* password, uint8_t* out);
// Same, but you choose the Argon2 memory (KiB) and passes (mostly for tests/tuning).
int  vault_seal_ex(const uint8_t* plain, size_t len, const char* password, uint8_t* out,
                   uint32_t kib, uint32_t passes);
// in/in_len is a sealed vault. out must have room for in_len - VAULT_OVERHEAD bytes
// (must not overlap in). Returns the plain length, or a negative VAULT_ERR_* code.
int  vault_open(const uint8_t* in, size_t in_len, const char* password, uint8_t* out);

// ---- self test ---------------------------------------------------------------------------
// Runs every primitive against the official test vectors and writes a readable
// report (one line each, ending with the total time) into report[0..capacity-1].
// Returns the number of tests that FAILED (0 = everything is fine).
int  crypto_selftest(char* report, int capacity);

#ifdef __cplusplus
}
#endif

#endif // GFX_CRYPTO_H
