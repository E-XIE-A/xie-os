// gfx_crypto.cpp - XIE's crypto library: friendly wrappers around Monocypher,
// the random number generator, and the password "vault".
//
// The hard maths (BLAKE2b, ChaCha20, Poly1305, X25519, Ed25519, Argon2) lives in
// gfx_monocypher.cpp / gfx_monocypher_ed25519.cpp. That code was written and audited by
// other people; we never change it. This file only glues those pieces together.
//
// =====================================================================================
// HONEST NOTES ABOUT THE RANDOM NUMBER GENERATOR (CSPRNG)
// =====================================================================================
// A computer is deterministic: to get *unpredictable* numbers we need physical
// noise ("entropy"). A hobby OS in an emulator has very little of it. What we use:
//
//   1. RDTSC "jitter": the CPU's cycle counter, read around tiny pieces of work. The time
//      each piece takes wobbles a little because of caches, interrupts and (in QEMU) the
//      host computer's own load. We take 1024 such samples the first time random numbers
//      are needed.
//   2. Keyboard and mouse timing: every key press / mouse packet records the cycle counter
//      (crypto_entropy_event, called from the interrupt handlers in kernel.cpp). Human
//      timing is hard to predict to the nanosecond.
//   3. The timer tick counter and the cycle counter at the moment of each request.
//   4. RDRAND (the CPU's hardware random generator) if CPUID says it exists. QEMU's default
//      CPU model does NOT offer it; "-cpu host" under KVM/WHPX usually does.
//
// All of it is mixed ("whitened") through BLAKE2b into a 32 byte key, and the actual
// random bytes come from ChaCha20 with that key. After every request the key is replaced
// by fresh keystream ("fast key erasure"), so stealing the state later does not reveal
// numbers you handed out earlier.
//
// WHAT THIS DOES *NOT* GIVE YOU:
//   * We cannot measure how many real bits of entropy sources 1-3 give. We never claim a
//     number. Under QEMU/TCG the cycle counter is derived from the host clock, so the
//     jitter is real but may be small, and a freshly booted, idle, scripted VM (no keyboard
//     or mouse use yet, no RDRAND) is the WORST case: an attacker who knows exactly how the
//     VM was started might guess the first outputs after a reboot. On real hardware, and
//     once a human has used the keyboard/mouse, it is much better.
//   * For long-lived secrets (identity keys, disk-encryption master keys) make the user type
//     or move the mouse first (check crypto_entropy_info), and/or feed in more data with
//     crypto_random_add. Better still: use hardware with RDRAND.
//   * ChaCha20/BLAKE2b are strong, so the output can never be *worse* than the entropy that
//     went in - but it can't be better either.
// =====================================================================================

// Small code matters more than speed here (the whole crypto library must stay under 45 KB).
#pragma GCC optimize("Os", "no-tree-loop-distribute-patterns")

#include "gfx_crypto.h"

// These live in kernel.cpp (the kernel heap and the 100 Hz timer tick counter).
void* kmalloc(unsigned int size);
void  kfree(void* pointer);
extern volatile unsigned int ticks;

// -------------------------------------------------------------------------------------
// 64-bit "remainder" helper.
// The kernel is linked without the compiler's support library (libgcc), but Argon2 needs
// "64-bit number % 32-bit number" once per memory block. The compiler turns that into a call
// to __umoddi3, so we provide it. It uses 64 fixed steps of shift-and-subtract and has no
// data-dependent branch. Valid for divisors below 2^63 (Argon2 uses small ones).
// -------------------------------------------------------------------------------------
extern "C" unsigned long long __umoddi3(unsigned long long a, unsigned long long b) {
    if (b == 0) return a;                       // dividing by zero is meaningless; just return a
    unsigned long long r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1);          // bring down the next bit of a
        unsigned long long diff = r - b;
        unsigned long long keep = 0ULL - (unsigned long long)(r < b);   // all ones when r < b
        r = (r & keep) | (diff & ~keep);        // r >= b ? r - b : r   (no branch)
    }
    return r;
}

// -------------------------------------------------------------------------------------
// Tiny CPU helpers
// -------------------------------------------------------------------------------------

// Reads the low 32 bits of the CPU's cycle counter (it ticks millions of times a second).
static inline uint32_t tsc_low() {
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return lo;
}

// Reads the high 32 bits of the cycle counter.
static inline uint32_t tsc_high() {
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return hi;
}

// Turns interrupts off and returns the old CPU flags so they can be restored exactly.
// We use this as a tiny lock: while interrupts are off no other task and no interrupt
// handler can touch the random generator's state.
static inline uint32_t irq_save() {
    __UINTPTR_TYPE__ flags;                                  // register-sized, so this works in 32-bit and 64-bit code
    asm volatile("pushf; pop %0; cli" : "=r"(flags) : : "memory");
    return (uint32_t)flags;
}

// Puts the CPU flags back (this re-enables interrupts only if they were on before).
static inline void irq_restore(uint32_t flags) {
    asm volatile("push %0; popf" : : "r"((__UINTPTR_TYPE__)flags) : "memory", "cc");
}

// Asks the CPU what it can do (CPUID leaf 1). ecx bit 30 = RDRAND, edx bit 4 = RDTSC.
static void cpu_features(int* has_rdrand, int* has_tsc) {
    uint32_t a = 1, b, c, d;
    asm volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    *has_rdrand = (c >> 30) & 1;
    *has_tsc    = (d >> 4) & 1;
}

// Tries the RDRAND instruction (up to 10 times, it can say "not ready"). Returns 1 and
// stores the value on success, 0 on failure.
static int rdrand32(uint32_t* out) {
    for (int tries = 0; tries < 10; tries++) {
        uint32_t value;
        uint8_t ok;
        asm volatile("rdrand %0; setc %1" : "=r"(value), "=qm"(ok) : : "cc");
        if (ok) { *out = value; return 1; }
    }
    return 0;
}

// -------------------------------------------------------------------------------------
// Random number generator state (all small: well under 1 KB of static memory)
// -------------------------------------------------------------------------------------
#define EV_RING_SIZE 64                  // how many key/mouse timing samples can wait

struct EventSample {
    uint32_t tsc;                        // cycle counter at the event
    uint32_t tag;                        // (timer ticks << 4) | which device
};

static volatile EventSample ev_ring[EV_RING_SIZE];   // filled by interrupts, emptied by crypto_random
static volatile uint32_t ev_head = 0;                // next slot the interrupt writes
static volatile uint32_t ev_tail = 0;                // next slot crypto_random reads
static volatile uint32_t ev_keyboard = 0;            // totals, for crypto_entropy_info
static volatile uint32_t ev_mouse = 0;

static uint8_t  rng_key[32];             // secret key of the ChaCha20 generator
static uint8_t  rng_pool[32];            // hash that soaks up all the entropy
static int      rng_ready = 0;           // 1 once the first jitter harvest is done
static uint32_t rng_reseeds = 0;         // how often we have reseeded

// Called by the keyboard (source 1) and mouse (source 2) interrupt handlers.
// It must be tiny and fast: it only stores the cycle counter and the tick counter in a
// ring buffer. If the ring is full the sample is simply dropped.
extern "C" void crypto_entropy_event(unsigned int source) {
    uint32_t head = ev_head;
    uint32_t next = (head + 1) % EV_RING_SIZE;
    if (source == 1) ev_keyboard = ev_keyboard + 1;
    if (source == 2) ev_mouse = ev_mouse + 1;
    if (next == ev_tail) return;         // ring full: drop this sample
    ev_ring[head].tsc = tsc_low();
    ev_ring[head].tag = (ticks << 4) | (source & 15);
    ev_head = next;
}

// Mixes data into the entropy pool: pool = BLAKE2b-256(pool || data). Works in small
// chunks so interrupts are never off for long.
static void pool_absorb(const void* data, size_t n) {
    const uint8_t* p = (const uint8_t*)data;
    while (n > 0) {
        size_t chunk = n > 256 ? 256 : n;
        uint32_t flags = irq_save();
        crypto_blake2b_ctx ctx;
        crypto_blake2b_init(&ctx, 32);
        crypto_blake2b_update(&ctx, rng_pool, 32);
        crypto_blake2b_update(&ctx, p, chunk);
        crypto_blake2b_final(&ctx, rng_pool);
        irq_restore(flags);
        crypto_wipe(&ctx, sizeof(ctx));
        p += chunk;
        n -= chunk;
    }
}

// First-time harvest: measures how long a little piece of busy work takes, 1024 times, and
// feeds all the timings into the pool. The work wobbles with caches, interrupts and host load.
static void gather_jitter() {
    uint32_t samples[64];
    volatile uint32_t sink = 0;          // "volatile" stops the compiler deleting our busy work
    for (int round = 0; round < 16; round++) {
        for (int i = 0; i < 64; i++) {
            uint32_t t0 = tsc_low();
            uint32_t x = t0;
            for (int k = 0; k < 24; k++) {          // some arithmetic plus memory traffic
                x = x * 1664525u + 1013904223u;
                sink = sink + (x >> 9);
            }
            uint32_t t1 = tsc_low();
            samples[i] = (t1 - t0) ^ (t1 << 16);    // keep both the duration and the time
        }
        pool_absorb(samples, sizeof(samples));
    }
    crypto_wipe(samples, sizeof(samples));
}

// Stirs everything into the generator key. The caller must have interrupts OFF (it uses the
// state). New key + new pool = BLAKE2b-512(label || old key || old pool || queued key/mouse
// samples || cycle counter || timer ticks || reseed counter || up to 8 RDRAND words).
static void rng_reseed_locked() {
    int has_rdrand, has_tsc;
    cpu_features(&has_rdrand, &has_tsc);

    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 64);
    crypto_blake2b_update(&ctx, (const uint8_t*)"XIE-CSPRNG-v1", 13);
    crypto_blake2b_update(&ctx, rng_key, 32);
    crypto_blake2b_update(&ctx, rng_pool, 32);

    // Take every waiting keyboard/mouse sample out of the ring.
    uint32_t drained[EV_RING_SIZE * 2];
    uint32_t count = 0;
    while (ev_tail != ev_head) {
        drained[count++] = ev_ring[ev_tail].tsc;
        drained[count++] = ev_ring[ev_tail].tag;
        ev_tail = (ev_tail + 1) % EV_RING_SIZE;
    }
    crypto_blake2b_update(&ctx, (const uint8_t*)drained, count * 4);

    uint32_t fresh[12];
    fresh[0] = tsc_low();
    fresh[1] = tsc_high();
    fresh[2] = ticks;
    fresh[3] = rng_reseeds;
    for (int i = 0; i < 8; i++) {
        uint32_t r = 0;
        if (has_rdrand) rdrand32(&r);    // if RDRAND fails we just mix in zero: other sources remain
        fresh[4 + i] = r;
    }
    crypto_blake2b_update(&ctx, (const uint8_t*)fresh, sizeof(fresh));

    uint8_t out[64];
    crypto_blake2b_final(&ctx, out);
    for (int i = 0; i < 32; i++) {
        rng_key[i]  = out[i];
        rng_pool[i] = out[32 + i];
    }
    rng_reseeds++;
    crypto_wipe(out, sizeof(out));
    crypto_wipe(drained, sizeof(drained));
    crypto_wipe(fresh, sizeof(fresh));
    crypto_wipe(&ctx, sizeof(ctx));
}

// Mixes data you supply into the pool (it only helps, it can never make the output worse).
extern "C" void crypto_random_add(const void* data, size_t n) {
    pool_absorb(data, n);
}

// Fills buf with n random bytes. Steps: (1) first time only: harvest CPU jitter,
// (2) reseed with everything new, (3) peel off a one-use ChaCha20 key and replace the
// stored key with the first block of keystream (so the old key is gone for good),
// (4) write the output from the next blocks.
extern "C" void crypto_random(void* buf, size_t n) {
    if (n == 0) return;
    if (!rng_ready) {
        gather_jitter();
        rng_ready = 1;
    }
    static const uint8_t zero_nonce[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    uint8_t one_use_key[32];
    uint32_t flags = irq_save();                     // lock: nobody else may touch the state now
    rng_reseed_locked();
    for (int i = 0; i < 32; i++) one_use_key[i] = rng_key[i];
    crypto_chacha20_djb(rng_key, 0, 32, one_use_key, zero_nonce, 0);   // block 0 becomes the new state key
    irq_restore(flags);
    crypto_chacha20_djb((uint8_t*)buf, 0, n, one_use_key, zero_nonce, 1);  // output uses blocks 1, 2, ...
    crypto_wipe(one_use_key, sizeof(one_use_key));
}

// Reports what the generator has to work with (for a UI that wants to nag the user).
extern "C" void crypto_entropy_info(CryptoEntropyInfo* info) {
    int has_rdrand, has_tsc;
    cpu_features(&has_rdrand, &has_tsc);
    info->rdrand = has_rdrand;
    info->tsc = has_tsc;
    info->keyboard_events = ev_keyboard;
    info->mouse_events = ev_mouse;
    info->reseeds = rng_reseeds;
}

// -------------------------------------------------------------------------------------
// Hashing, comparing, wiping
// -------------------------------------------------------------------------------------

// BLAKE2b hash with a 32 byte result.
extern "C" void crypto_hash(uint8_t out[32], const void* data, size_t len) {
    crypto_blake2b(out, 32, (const uint8_t*)data, len);
}

// BLAKE2b with a secret key mixed in (a MAC). key_len must be 1..64.
extern "C" void crypto_hash_keyed(uint8_t out[32], const void* key, size_t key_len,
                                  const void* data, size_t len) {
    crypto_blake2b_keyed(out, 32, (const uint8_t*)key, key_len, (const uint8_t*)data, len);
}

// Compares two byte arrays in constant time: it always looks at every byte and only at the
// end decides. Returns 1 when equal, 0 when different.
extern "C" int crypto_equal(const void* a, const void* b, size_t n) {
    const uint8_t* x = (const uint8_t*)a;
    const uint8_t* y = (const uint8_t*)b;
    uint32_t diff = 0;
    for (size_t i = 0; i < n; i++) {
        diff |= (uint32_t)(x[i] ^ y[i]);         // any difference sets some bit
    }
    // Turn "diff == 0" into 1 and anything else into 0 without branching:
    // (diff - 1) has its top bit set only when diff was 0.
    return (int)(((diff - 1u) >> 31) & 1u);
}

// Zeroes memory through a volatile pointer so the compiler cannot skip it as "dead".
extern "C" void crypto_secure_wipe(void* p, size_t n) {
    crypto_wipe(p, n);                           // Monocypher's version is volatile based
}

// -------------------------------------------------------------------------------------
// Authenticated encryption (XChaCha20-Poly1305)
// -------------------------------------------------------------------------------------

// Encrypts plain[0..len) into out[0..len) and puts the 16 byte tag right after it.
extern "C" void crypto_lock(uint8_t* out, const uint8_t* plain, size_t len,
                            const uint8_t key[32], const uint8_t nonce[24],
                            const uint8_t* ad, size_t ad_len) {
    crypto_aead_lock(out, out + len, key, nonce, ad, ad_len, plain, len);
}

// Checks the tag at the end of "in", then decrypts. Returns 0 on success, -1 on any mismatch.
extern "C" int crypto_unlock(uint8_t* plain, const uint8_t* in, size_t in_len,
                             const uint8_t key[32], const uint8_t nonce[24],
                             const uint8_t* ad, size_t ad_len) {
    if (in_len < CRYPTO_TAG_BYTES) return -1;    // too short to even hold a tag
    size_t len = in_len - CRYPTO_TAG_BYTES;
    return crypto_aead_unlock(plain, in + len, key, nonce, ad, ad_len, in, len) == 0 ? 0 : -1;
}

// -------------------------------------------------------------------------------------
// X25519 key exchange
// -------------------------------------------------------------------------------------

// Creates a random secret key and its matching public key.
extern "C" void crypto_dh_keypair(uint8_t secret[32], uint8_t pub[32]) {
    crypto_random(secret, 32);
    crypto_x25519_public_key(pub, secret);
}

// Computes the shared secret. Returns -1 (and zeroes the output) when the other side's
// public key was one of the "bad" points that always produce an all-zero result.
extern "C" int crypto_dh_shared(uint8_t shared[32], const uint8_t my_secret[32],
                                const uint8_t their_public[32]) {
    crypto_x25519(shared, my_secret, their_public);
    uint8_t any = 0;
    for (int i = 0; i < 32; i++) any |= shared[i];
    if (any == 0) return -1;
    return 0;
}

// Shared secret -> a proper 32 byte key: BLAKE2b("XIE-X25519-v1" || shared || low public
// || high public). Both public keys go in (smaller one first) so both sides agree.
extern "C" int crypto_dh_session_key(uint8_t key[32], const uint8_t my_secret[32],
                                     const uint8_t my_public[32], const uint8_t their_public[32]) {
    uint8_t shared[32];
    if (crypto_dh_shared(shared, my_secret, their_public) != 0) return -1;
    const uint8_t* low = my_public;
    const uint8_t* high = their_public;
    for (int i = 0; i < 32; i++) {               // public data, so a normal comparison is fine
        if (my_public[i] != their_public[i]) {
            if (my_public[i] > their_public[i]) { low = their_public; high = my_public; }
            break;
        }
    }
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    crypto_blake2b_update(&ctx, (const uint8_t*)"XIE-X25519-v1", 13);
    crypto_blake2b_update(&ctx, shared, 32);
    crypto_blake2b_update(&ctx, low, 32);
    crypto_blake2b_update(&ctx, high, 32);
    crypto_blake2b_final(&ctx, key);
    crypto_wipe(shared, sizeof(shared));
    crypto_wipe(&ctx, sizeof(ctx));
    return 0;
}

// -------------------------------------------------------------------------------------
// Ed25519 signatures (the standard RFC 8032 version, built on SHA-512)
// -------------------------------------------------------------------------------------

// Makes a key pair from a seed we pick at random.
extern "C" void crypto_sign_keypair(uint8_t secret[64], uint8_t pub[32]) {
    uint8_t seed[32];
    crypto_random(seed, 32);
    crypto_ed25519_key_pair(secret, pub, seed);  // this also wipes the seed
}

// Makes a key pair from the caller's seed (the caller's copy is left untouched).
extern "C" void crypto_sign_keypair_from_seed(uint8_t secret[64], uint8_t pub[32],
                                              const uint8_t seed[32]) {
    uint8_t copy[32];
    for (int i = 0; i < 32; i++) copy[i] = seed[i];
    crypto_ed25519_key_pair(secret, pub, copy);  // wipes "copy"
}

// Signs a message with the secret key.
extern "C" void crypto_sign(uint8_t sig[64], const uint8_t secret[64], const void* msg, size_t len) {
    crypto_ed25519_sign(sig, secret, (const uint8_t*)msg, len);
}

// Returns 0 if the signature is valid, -1 otherwise.
extern "C" int crypto_sign_verify(const uint8_t sig[64], const uint8_t pub[32],
                                  const void* msg, size_t len) {
    return crypto_ed25519_check(sig, pub, (const uint8_t*)msg, len) == 0 ? 0 : -1;
}

// -------------------------------------------------------------------------------------
// Argon2id password hashing
// -------------------------------------------------------------------------------------

// Argon2id deliberately fills a big chunk of memory (kib KiB) and re-reads it in an
// unpredictable pattern, which makes password guessing expensive even for graphics
// cards. The chunk comes from the kernel heap (kmalloc), NOT from static memory, and is
// wiped and freed afterwards. Uses 1 lane (no parallelism: the kernel is single-core).
extern "C" int crypto_password_hash(uint8_t out[32], const void* password, size_t password_len,
                                    const uint8_t salt[16], uint32_t kib, uint32_t passes) {
    if (kib < 8 || kib > 1048576u || passes < 1) return -1;   // 1048576 KiB = 1 GiB sanity limit
    uint32_t bytes = kib * 1024u;
    uint8_t* work = (uint8_t*)kmalloc(bytes);
    if (work == 0) return -1;                                   // heap too small / fragmented

    crypto_argon2_config config;
    config.algorithm = CRYPTO_ARGON2_ID;
    config.nb_blocks = kib;                                     // one block = 1 KiB
    config.nb_passes = passes;
    config.nb_lanes  = 1;
    crypto_argon2_inputs inputs;
    inputs.pass = (const uint8_t*)password;
    inputs.salt = salt;
    inputs.pass_size = (uint32_t)password_len;
    inputs.salt_size = CRYPTO_SALT_BYTES;
    crypto_argon2(out, 32, work, config, inputs, crypto_argon2_no_extras);

    crypto_wipe(work, bytes);                                   // the work area holds secrets
    kfree(work);
    return 0;
}

// -------------------------------------------------------------------------------------
// The vault: password -> Argon2id -> key; random nonce; XChaCha20-Poly1305
// -------------------------------------------------------------------------------------
// Header (52 bytes, all of it is authenticated by the tag, so changing any byte of it,
// e.g. lowering the Argon2 cost, makes opening fail):
//    0  "XVLT"        magic
//    4  1 byte        version (1)
//    5  1 byte        kdf id (1 = Argon2id, 1 lane)
//    6  1 byte        Argon2 passes
//    7  1 byte        reserved, 0
//    8  4 bytes       Argon2 memory in KiB, little endian
//   12  16 bytes      salt (random)
//   28  24 bytes      nonce (random)

// Length of a C string (we have no libc).
static size_t text_length(const char* s) {
    size_t n = 0;
    while (s[n] != 0) n++;
    return n;
}

// Encrypts plain[0..len) into out with a password. Cost: kib KiB of memory, "passes" passes.
extern "C" int vault_seal_ex(const uint8_t* plain, size_t len, const char* password,
                             uint8_t* out, uint32_t kib, uint32_t passes) {
    if (kib < 8 || passes < 1 || passes > 255) return VAULT_ERR_FORMAT;
    if (len > 0x7FFFFF00u) return VAULT_ERR_FORMAT;            // keep sizes inside int
    uint8_t* header = out;
    header[0] = 'X'; header[1] = 'V'; header[2] = 'L'; header[3] = 'T';
    header[4] = 1;                                              // format version
    header[5] = 1;                                              // 1 = Argon2id
    header[6] = (uint8_t)passes;
    header[7] = 0;
    header[8]  = (uint8_t)(kib);
    header[9]  = (uint8_t)(kib >> 8);
    header[10] = (uint8_t)(kib >> 16);
    header[11] = (uint8_t)(kib >> 24);
    crypto_random(header + 12, 16);                             // salt
    crypto_random(header + 28, 24);                             // nonce: random 192-bit values never repeat in practice

    uint8_t key[32];
    if (crypto_password_hash(key, password, text_length(password), header + 12, kib, passes) != 0) {
        crypto_wipe(out, VAULT_HEADER_BYTES);
        return VAULT_ERR_MEMORY;
    }
    // Header is the "associated data": authenticated, not encrypted.
    crypto_lock(out + VAULT_HEADER_BYTES, plain, len, key, header + 28, header, VAULT_HEADER_BYTES);
    crypto_wipe(key, sizeof(key));
    return (int)(len + VAULT_OVERHEAD);
}

// Encrypts with the default cost (8 MB, 8 passes).
extern "C" int vault_seal(const uint8_t* plain, size_t len, const char* password, uint8_t* out) {
    return vault_seal_ex(plain, len, password, out, CRYPTO_PW_KIB, CRYPTO_PW_PASSES);
}

// Decrypts a sealed vault. The cost parameters come from the (authenticated) header; we
// refuse silly values so a hostile file can't make us allocate gigabytes or loop forever.
extern "C" int vault_open(const uint8_t* in, size_t in_len, const char* password, uint8_t* out) {
    if (in_len < VAULT_OVERHEAD || in_len > 0x7FFFFF00u) return VAULT_ERR_FORMAT;
    if (in[0] != 'X' || in[1] != 'V' || in[2] != 'L' || in[3] != 'T') return VAULT_ERR_FORMAT;
    if (in[4] != 1 || in[5] != 1 || in[7] != 0) return VAULT_ERR_FORMAT;
    uint32_t passes = in[6];
    uint32_t kib = (uint32_t)in[8] | ((uint32_t)in[9] << 8) | ((uint32_t)in[10] << 16) | ((uint32_t)in[11] << 24);
    if (passes < 1 || passes > 16) return VAULT_ERR_FORMAT;
    if (kib < 8 || kib > 65536u) return VAULT_ERR_FORMAT;       // at most 64 MB

    uint8_t key[32];
    if (crypto_password_hash(key, password, text_length(password), in + 12, kib, passes) != 0) {
        return VAULT_ERR_MEMORY;
    }
    int result = crypto_unlock(out, in + VAULT_HEADER_BYTES, in_len - VAULT_HEADER_BYTES,
                               key, in + 28, in, VAULT_HEADER_BYTES);
    crypto_wipe(key, sizeof(key));
    if (result != 0) return VAULT_ERR_AUTH;
    return (int)(in_len - VAULT_OVERHEAD);
}
