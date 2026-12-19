// gfx_crypto_test.cpp - the "cryptotest" self test.
//
// It runs every primitive against OFFICIAL test vectors (the example numbers published in
// the standards) and prints PASS or FAIL for each. If a vector fails, the crypto is wrong:
// do not use it. Vectors (all verified against independent implementations too):
//   RFC 7693  BLAKE2b ("abc")            RFC 8439  ChaCha20-Poly1305 and Poly1305
//   draft-irtf-cfrg-xchacha  XChaCha20-Poly1305 (the A.3.1 example)
//   RFC 7748  X25519 (section 5.2 and 6.1)   RFC 8032  Ed25519 (section 7.1, tests 1-3)
//   RFC 9106  Argon2id (section 5.3)
// Besides the vectors it also checks that tampering is detected, that the random numbers
// look sane, that constant-time compare / wipe work, and that the vault round-trips.

// Small code matters more than speed here (the whole crypto library must stay under 45 KB).
#pragma GCC optimize("Os", "no-tree-loop-distribute-patterns")

#include "gfx_crypto.h"

extern volatile unsigned int ticks;   // 100 ticks per second (kernel.cpp)
void* kmalloc(unsigned int size);
void  kfree(void* pointer);

// ---- test vectors (hexadecimal text; "hex()" below turns them into bytes) ----
static const char* V_BLAKE2B_ABC = "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d17d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923";
static const char* V_BLAKE2B_256_ABC = "bddd813c634239723171ef3fee98579b94964e3bb1cb3e427262c8c068d52319";

static const char* V_POLY_KEY = "85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b";
static const char* V_POLY_TAG = "a8061dc1305136c6c22b8baf0c0127a9";

// RFC 8439 section 2.8.2 (ChaCha20-Poly1305, 96 bit nonce)
static const char* V_AEAD_KEY = "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f";
static const char* V_AEAD_NONCE = "070000004041424344454647";
static const char* V_AEAD_AD = "50515253c0c1c2c3c4c5c6c7";
static const char* V_AEAD_CT = "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116";
static const char* V_AEAD_TAG = "1ae10b594f09e26a7e902ecbd0600691";

// XChaCha20-Poly1305 (draft-irtf-cfrg-xchacha A.3.1: 192 bit nonce)
static const char* V_XNONCE = "404142434445464748494a4b4c4d4e4f5051525354555657";
static const char* V_XCT = "bd6d179d3e83d43b9576579493c0e939572a1700252bfaccbed2902c21396cbb731c7f1b0b4aa6440bf3a82f4eda7e39ae64c6708c54c216cb96b72e1213b4522f8c9ba40db5d945b11b69b982c1bb9e3f3fac2bc369488f76b2383565d3fff921f9664c97637da9768812f615c68b13b52e";
static const char* V_XTAG = "c0875924c1c7987947deafd8780acf49";

// The plain text used by both AEAD examples (114 characters).
static const char* PLAIN_TEXT =
    "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";

// X25519
static const char* V_X_SCALAR = "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4";
static const char* V_X_U = "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c";
static const char* V_X_OUT = "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552";
static const char* V_ALICE_SK = "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a";
static const char* V_ALICE_PK = "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a";
static const char* V_BOB_SK = "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb";
static const char* V_BOB_PK = "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f";
static const char* V_SHARED = "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742";

// Ed25519: seed, public key, message, signature
struct EdVector { const char* seed; const char* pub; const char* msg; const char* sig; };
static const EdVector ED_VECTORS[3] = {
    { "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
      "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
      "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b" },
    { "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
      "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
      "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00" },
    { "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
      "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
      "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a" }
};

// Argon2id RFC 9106 section 5.3 (password 32x01, salt 16x02, secret 8x03, data 12x04,
// 32 KiB memory, 3 passes, 4 lanes, 32 byte tag)
static const char* V_ARGON_TAG = "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659";

// ---- tiny helpers ----

// Converts hex text ("0a1b") into bytes. Returns how many bytes were produced.
static int hex(const char* text, uint8_t* out) {
    int n = 0;
    while (text[0] != 0 && text[1] != 0) {
        int v = 0;
        for (int k = 0; k < 2; k++) {
            char c = text[k];
            v = v * 16 + (c >= 'a' ? c - 'a' + 10 : c - '0');
        }
        out[n++] = (uint8_t)v;
        text += 2;
    }
    return n;
}

// Length of a C string.
static int text_len(const char* s) {
    int n = 0;
    while (s[n] != 0) n++;
    return n;
}

// Does the hex text "expected" describe exactly the same bytes as got[0..n)?
static int same_as(const char* expected, const uint8_t* got, int n) {
    uint8_t want[160];
    if (text_len(expected) != 2 * n || n > (int)sizeof(want)) return 0;
    hex(expected, want);
    return crypto_equal(want, got, n);
}

// A report is just text being appended to a buffer.
struct Report {
    char* buf;
    int cap;
    int len;
    int failures;
};

// Appends a C string to the report (cuts it off if the buffer is full).
static void put(Report& r, const char* s) {
    while (*s != 0 && r.len < r.cap - 1) r.buf[r.len++] = *s++;
    r.buf[r.len] = 0;
}

// Appends a number in decimal.
static void put_num(Report& r, uint32_t v) {
    char digits[12];
    int n = 0;
    if (v == 0) digits[n++] = '0';
    while (v > 0) { digits[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) {
        char one[2] = { digits[--n], 0 };
        put(r, one);
    }
}

// Writes one result line like "X25519 (RFC 7748) ............ PASS" and counts failures.
static void result_line(Report& r, const char* name, int ok) {
    int start = r.len;
    put(r, name);
    put(r, " ");
    while (r.len - start < 46) put(r, ".");
    put(r, ok ? " PASS\n" : " FAIL\n");
    if (!ok) r.failures++;
}

// ---- the individual tests (each returns 1 for pass, 0 for fail) ----

// BLAKE2b-512("abc") from RFC 7693 appendix A, and BLAKE2b-256("abc").
static int test_blake2b() {
    uint8_t out[64];
    crypto_blake2b(out, 64, (const uint8_t*)"abc", 3);
    int ok = same_as(V_BLAKE2B_ABC, out, 64);
    uint8_t h[32];
    crypto_hash(h, "abc", 3);
    ok &= same_as(V_BLAKE2B_256_ABC, h, 32);
    // Streaming (feeding the data in two pieces) must give the same answer as one shot.
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, 32);
    crypto_blake2b_update(&ctx, (const uint8_t*)"a", 1);
    crypto_blake2b_update(&ctx, (const uint8_t*)"bc", 2);
    crypto_blake2b_final(&ctx, h);
    ok &= same_as(V_BLAKE2B_256_ABC, h, 32);
    return ok;
}

// RFC 8439: Poly1305 (section 2.5.2) and the full ChaCha20-Poly1305 AEAD (section 2.8.2),
// including decrypting it again and rejecting a damaged copy.
static int test_chacha_poly() {
    uint8_t key[32], nonce[12], ad[12], tag[16], poly_key[32];
    hex(V_AEAD_KEY, key); hex(V_AEAD_NONCE, nonce); hex(V_AEAD_AD, ad);
    hex(V_POLY_KEY, poly_key);
    crypto_poly1305(tag, (const uint8_t*)"Cryptographic Forum Research Group", 34, poly_key);
    int ok = same_as(V_POLY_TAG, tag, 16);

    uint8_t ct[114], plain[114];
    int plain_len = text_len(PLAIN_TEXT);
    crypto_aead_ctx ctx;
    crypto_aead_init_ietf(&ctx, key, nonce);
    crypto_aead_write(&ctx, ct, tag, ad, 12, (const uint8_t*)PLAIN_TEXT, plain_len);
    ok &= (plain_len == 114);
    ok &= same_as(V_AEAD_CT, ct, 114);
    ok &= same_as(V_AEAD_TAG, tag, 16);

    crypto_aead_init_ietf(&ctx, key, nonce);
    ok &= (crypto_aead_read(&ctx, plain, tag, ad, 12, ct, 114) == 0);
    ok &= crypto_equal(plain, PLAIN_TEXT, 114);
    ct[5] ^= 1;                                        // damage one bit
    crypto_aead_init_ietf(&ctx, key, nonce);
    ok &= (crypto_aead_read(&ctx, plain, tag, ad, 12, ct, 114) != 0);
    return ok;
}

// XChaCha20-Poly1305 through XIE's own crypto_lock/crypto_unlock, plus tamper checks.
static int test_xchacha() {
    uint8_t key[32], nonce[24], ad[12], sealed[114 + 16], plain[114];
    hex(V_AEAD_KEY, key); hex(V_XNONCE, nonce); hex(V_AEAD_AD, ad);
    crypto_lock(sealed, (const uint8_t*)PLAIN_TEXT, 114, key, nonce, ad, 12);
    int ok = same_as(V_XCT, sealed, 114) && same_as(V_XTAG, sealed + 114, 16);
    ok &= (crypto_unlock(plain, sealed, 130, key, nonce, ad, 12) == 0);
    ok &= crypto_equal(plain, PLAIN_TEXT, 114);

    sealed[3] ^= 0x01;                                 // flip a ciphertext bit
    ok &= (crypto_unlock(plain, sealed, 130, key, nonce, ad, 12) != 0);
    sealed[3] ^= 0x01;
    sealed[129] ^= 0x80;                               // flip a tag bit
    ok &= (crypto_unlock(plain, sealed, 130, key, nonce, ad, 12) != 0);
    sealed[129] ^= 0x80;
    ad[0] ^= 1;                                        // different associated data
    ok &= (crypto_unlock(plain, sealed, 130, key, nonce, ad, 12) != 0);
    ad[0] ^= 1;
    nonce[23] ^= 1;                                    // different nonce
    ok &= (crypto_unlock(plain, sealed, 130, key, nonce, ad, 12) != 0);
    ok &= (crypto_unlock(plain, sealed, 5, key, nonce, ad, 12) != 0);   // too short for a tag
    return ok;
}

// RFC 7748: the raw scalar multiplication (5.2) and the Alice/Bob exchange (6.1).
static int test_x25519() {
    uint8_t k[32], u[32], out[32];
    hex(V_X_SCALAR, k); hex(V_X_U, u);
    crypto_x25519(out, k, u);
    int ok = same_as(V_X_OUT, out, 32);

    uint8_t a_sk[32], a_pk[32], b_sk[32], b_pk[32], s1[32], s2[32];
    hex(V_ALICE_SK, a_sk); hex(V_BOB_SK, b_sk);
    crypto_x25519_public_key(a_pk, a_sk);
    crypto_x25519_public_key(b_pk, b_sk);
    ok &= same_as(V_ALICE_PK, a_pk, 32) && same_as(V_BOB_PK, b_pk, 32);
    ok &= (crypto_dh_shared(s1, a_sk, b_pk) == 0) && (crypto_dh_shared(s2, b_sk, a_pk) == 0);
    ok &= same_as(V_SHARED, s1, 32) && same_as(V_SHARED, s2, 32);

    uint8_t k1[32], k2[32];                           // both sides must derive the same session key
    ok &= (crypto_dh_session_key(k1, a_sk, a_pk, b_pk) == 0) && (crypto_dh_session_key(k2, b_sk, b_pk, a_pk) == 0);
    ok &= crypto_equal(k1, k2, 32);
    uint8_t zero_pk[32];
    for (int i = 0; i < 32; i++) zero_pk[i] = 0;      // an invalid peer key must be refused
    ok &= (crypto_dh_shared(s1, a_sk, zero_pk) != 0);
    return ok;
}

// RFC 8032 section 7.1 tests 1-3: key from seed, signature, verify, and bad-signature rejection.
static int test_ed25519() {
    int ok = 1;
    for (int t = 0; t < 3; t++) {
        uint8_t seed[32], secret[64], pub[32], msg[8], sig[64];
        hex(ED_VECTORS[t].seed, seed);
        int msg_len = hex(ED_VECTORS[t].msg, msg);
        crypto_sign_keypair_from_seed(secret, pub, seed);
        ok &= same_as(ED_VECTORS[t].pub, pub, 32);
        crypto_sign(sig, secret, msg, msg_len);
        ok &= same_as(ED_VECTORS[t].sig, sig, 64);
        ok &= (crypto_sign_verify(sig, pub, msg, msg_len) == 0);
        sig[10] ^= 1;                                  // damaged signature must fail
        ok &= (crypto_sign_verify(sig, pub, msg, msg_len) != 0);
        sig[10] ^= 1;
        msg[0] ^= 1;                                   // different message must fail (empty msg: skipped)
        if (msg_len > 0) ok &= (crypto_sign_verify(sig, pub, msg, msg_len) != 0);
    }
    return ok;
}

// RFC 9106 section 5.3 Argon2id example (small memory: 32 KiB, 4 lanes).
static int test_argon2id() {
    uint8_t pass[32], salt[16], secret[8], data[12], tag[32];
    for (int i = 0; i < 32; i++) pass[i] = 1;
    for (int i = 0; i < 16; i++) salt[i] = 2;
    for (int i = 0; i < 8; i++) secret[i] = 3;
    for (int i = 0; i < 12; i++) data[i] = 4;
    uint8_t* work = (uint8_t*)kmalloc(32 * 1024);      // from the kernel heap, never static memory
    if (work == 0) return 0;
    crypto_argon2_config config = { CRYPTO_ARGON2_ID, 32, 3, 4 };
    crypto_argon2_inputs inputs = { pass, salt, 32, 16 };
    crypto_argon2_extras extras = { secret, data, 8, 12 };
    crypto_argon2(tag, 32, work, config, inputs, extras);
    crypto_wipe(work, 32 * 1024);
    kfree(work);
    return same_as(V_ARGON_TAG, tag, 32);
}

// Sanity checks for the random generator. NOT a proof of quality (see the notes in
// gfx_crypto.cpp): two outputs must differ, and 512 bytes should be about half ones.
static int test_random() {
    uint8_t a[32], b[32], big[512];
    crypto_random(a, 32);
    crypto_random(b, 32);
    int ok = !crypto_equal(a, b, 32);
    uint8_t zero[32];
    for (int i = 0; i < 32; i++) zero[i] = 0;
    ok &= !crypto_equal(a, zero, 32);
    crypto_random(big, 512);
    int ones = 0;
    for (int i = 0; i < 512; i++)
        for (int bit = 0; bit < 8; bit++) ones += (big[i] >> bit) & 1;
    ok &= (ones > 1792 && ones < 2304);                // 4096 bits: expect 2048 +/- 6 sigma (192)
    crypto_random(big, 0);                              // asking for nothing must be harmless
    crypto_wipe(big, sizeof(big));
    return ok;
}

// crypto_equal must say yes/no correctly (also for a difference in the first or last byte),
// and crypto_secure_wipe must really zero the memory.
static int test_ct_and_wipe() {
    uint8_t a[48], b[48];
    for (int i = 0; i < 48; i++) { a[i] = (uint8_t)(i * 7 + 1); b[i] = a[i]; }
    int ok = crypto_equal(a, b, 48) == 1;
    b[0] ^= 0x80;  ok &= crypto_equal(a, b, 48) == 0;  b[0] ^= 0x80;
    b[47] ^= 1;    ok &= crypto_equal(a, b, 48) == 0;  b[47] ^= 1;
    ok &= crypto_equal(a, b, 0) == 1;
    crypto_secure_wipe(b, 48);
    for (int i = 0; i < 48; i++) ok &= (b[i] == 0);
    return ok;
}

// The vault: seal then open (small, quick Argon2 settings), check size and header,
// then check that a wrong password, a flipped byte and a truncated file are all refused.
static int test_vault() {
    const char* secret_text = "Top secret: the cake is real.";
    int len = text_len(secret_text);
    uint8_t sealed[128], opened[128];
    int n = vault_seal_ex((const uint8_t*)secret_text, len, "correct horse", sealed, 64, 2);
    int ok = (n == len + VAULT_OVERHEAD);
    ok &= (sealed[0] == 'X' && sealed[1] == 'V' && sealed[2] == 'L' && sealed[3] == 'T' && sealed[4] == 1);
    ok &= (vault_open(sealed, n, "correct horse", opened) == len);
    ok &= crypto_equal(opened, secret_text, len);
    ok &= (vault_open(sealed, n, "wrong horse", opened) == VAULT_ERR_AUTH);
    sealed[60] ^= 1;                                   // inside the ciphertext
    ok &= (vault_open(sealed, n, "correct horse", opened) == VAULT_ERR_AUTH);
    sealed[60] ^= 1;
    sealed[6] ^= 1;                                    // inside the header (Argon2 passes)
    ok &= (vault_open(sealed, n, "correct horse", opened) != len);
    sealed[6] ^= 1;
    ok &= (vault_open(sealed, 20, "correct horse", opened) == VAULT_ERR_FORMAT);
    sealed[0] = 'Y';
    ok &= (vault_open(sealed, n, "correct horse", opened) == VAULT_ERR_FORMAT);
    sealed[0] = 'X';
    ok &= (vault_open(sealed, n, "correct horse", opened) == len);   // restored: opens again
    // an empty file is a valid thing to seal
    n = vault_seal_ex((const uint8_t*)"", 0, "pw", sealed, 8, 1);
    ok &= (n == VAULT_OVERHEAD) && (vault_open(sealed, n, "pw", opened) == 0);
    return ok;
}

// Runs everything and writes the report. Returns the number of failed tests.
extern "C" int crypto_selftest(char* report, int capacity) {
    Report r = { report, capacity, 0, 0 };
    report[0] = 0;
    unsigned int start = ticks;

    result_line(r, "BLAKE2b hash (RFC 7693)", test_blake2b());
    result_line(r, "ChaCha20-Poly1305 (RFC 8439)", test_chacha_poly());
    result_line(r, "XChaCha20-Poly1305 lock/unlock", test_xchacha());
    result_line(r, "X25519 key exchange (RFC 7748)", test_x25519());
    result_line(r, "Ed25519 signatures (RFC 8032)", test_ed25519());
    result_line(r, "Argon2id (RFC 9106)", test_argon2id());
    result_line(r, "Random numbers (sanity only)", test_random());
    result_line(r, "Constant-time compare + wipe", test_ct_and_wipe());
    result_line(r, "Vault seal/open (XVLT)", test_vault());

    // Time the real password-hashing cost (8 MB, 8 passes): not a pass/fail test of the maths,
    // only fails if the kernel heap cannot supply the memory.
    uint8_t key[32], salt[16];
    for (int i = 0; i < 16; i++) salt[i] = (uint8_t)i;
    unsigned int kdf_start = ticks;
    int kdf_ok = (crypto_password_hash(key, "password", 8, salt, CRYPTO_PW_KIB, CRYPTO_PW_PASSES) == 0);
    unsigned int kdf_ticks = ticks - kdf_start;
    crypto_wipe(key, sizeof(key));
    result_line(r, "Password hash 8 MB heap work area", kdf_ok);
    put(r, "  (8 MB x 8 passes took ");
    put_num(r, kdf_ticks * 10);
    put(r, " ms)\n");

    CryptoEntropyInfo info;
    crypto_entropy_info(&info);
    put(r, "Entropy: rdrand ");
    put(r, info.rdrand ? "yes" : "no");
    put(r, ", key events ");
    put_num(r, info.keyboard_events);
    put(r, ", mouse events ");
    put_num(r, info.mouse_events);
    put(r, "\n");

    if (r.failures == 0) put(r, "ALL TESTS PASSED in ");
    else { put_num(r, (uint32_t)r.failures); put(r, " TEST(S) FAILED in "); }
    put_num(r, (ticks - start) * 10);
    put(r, " ms\n");
    return r.failures;
}
