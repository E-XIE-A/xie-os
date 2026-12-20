# XIE crypto library

XIE has a small cryptography library inside the kernel. It is the foundation for later
features: an encrypted drive, password hashing for log-on profiles, a VPN, and TLS.

> **The most important rule: never invent your own crypto.** Every primitive here was designed
> and reviewed by professional cryptographers, and the code comes from **Monocypher**, a small,
> audited, public-domain library. XIE only adds glue code. If you need something that is not
> in `gfx_crypto.h`, ask for a standard algorithm — do not make one up.

## Files

| File | What it is |
|---|---|
| `gfx_monocypher.cpp` / `.h` | Monocypher 4.0.3 (by Loup Vaillant, licence BSD-2-Clause **or** CC0 public domain). The maths. Never edit the algorithms. |
| `gfx_monocypher_ed25519.cpp` / `.h` | Monocypher's optional SHA-512 + standard Ed25519 (RFC 8032). |
| `gfx_crypto.cpp` / `.h` | XIE's friendly API, the random number generator and the vault. **Start reading here.** |
| `gfx_crypto_test.cpp` | The `cryptotest` self test (official test vectors). |

The files are called `gfx_*.cpp` only because `build.sh` compiles every `gfx*.cpp` file.
Changes XIE made to Monocypher are listed at the top of `gfx_monocypher.cpp`
(smaller code with `-Os`, BLAKE2b loop not unrolled, unused "Elligator/dirty key" part switched off).

## Try it

Start XIE, open **Terminal** from the Start menu and type:

```
cryptotest
```

It checks every primitive against the official example numbers from the standards and prints
`PASS` or `FAIL` for each, plus the time (about one second; most of it is the password hash).
If anything says `FAIL`, do not trust the crypto.

## The primitives, one by one

### BLAKE2b — hashing (`crypto_hash`, `crypto_hash_keyed`)
* **What:** turns any amount of data into a fixed-size "fingerprint" (32 bytes here). The same
  data always gives the same fingerprint; changing one bit changes it completely; you cannot go
  backwards from the fingerprint to the data.
* **Why:** to check files are unchanged, to build other tools (key derivation, random numbers).
  With a secret key (`crypto_hash_keyed`) it is a *MAC*: proof that someone who knows the key made it.
* **Never:** use a plain hash to store passwords (it is far too fast to guess — use Argon2id), and
  never use MD5 or SHA-1 for anything new.

### XChaCha20-Poly1305 — encryption that detects tampering (`crypto_lock` / `crypto_unlock`)
* **What:** *ChaCha20* scrambles the data with a key; *Poly1305* adds a 16 byte tag that proves
  nobody changed the message (together this is called an AEAD). The "X" means the nonce is 24 bytes
  long, which is long enough to pick **at random** safely.
* **Why:** it is the standard modern choice (also used in TLS and WireGuard-like VPNs). One call
  gives you secrecy *and* tamper detection, so you cannot forget the second half.
* **Never reuse a nonce** with the same key. Reuse lets an attacker XOR two messages together and
  recover both, and it can leak the authentication key. Use `crypto_random(nonce, 24)` every time.
* **Never** use the decrypted data if `crypto_unlock` returned `-1`. (XIE's version writes nothing then.)
* The optional "associated data" (`ad`) is data that is authenticated but **not** encrypted, such as a
  file header. Decrypting with different `ad` fails.

### X25519 — key exchange (`crypto_dh_keypair`, `crypto_dh_session_key`)
* **What:** two people each make a secret and a public key. They swap **public** keys over an open
  line, and both compute the **same** shared secret that an eavesdropper cannot compute.
* **Why:** it is how a VPN or TLS session gets its key without ever sending the key.
* **Never:** use the raw shared secret as a key — pass it through `crypto_dh_session_key` (it hashes in
  both public keys). Never send your secret key. Make a fresh key pair for each session if you can.
* **Careful:** X25519 alone does not prove *who* you are talking to. An attacker in the middle can
  swap the public keys. Combine it with signatures (below) or known/pinned public keys.

### Ed25519 — digital signatures (`crypto_sign`, `crypto_sign_verify`)
* **What:** a secret key signs a message; anyone with the public key can check the signature, but
  nobody can forge it without the secret key.
* **Why:** to prove an update, a file, or a server really comes from its owner.
* **Never:** share the 64 byte secret key. Never skip `crypto_sign_verify` or ignore its result
  (`0` = valid). XIE uses the standard RFC 8032 version so signatures work with other software.

### Argon2id — password hashing (`crypto_password_hash`)
* **What:** turns a password and a random **salt** into a 32 byte key, deliberately slowly and
  using lots of memory (8 MB, 8 passes by default, about a second in QEMU).
* **Why:** people pick guessable passwords. If an attacker steals the stored result they have to try
  guesses one by one, and each guess costs them 8 MB of RAM and a second of work, which makes
  graphics cards and special hardware much less useful.
* **Never:** store or compare passwords with a plain hash. Never reuse a salt across users/files
  (the salt is not secret, but it must be random and unique). Never lower the cost "to make it faster"
  without a very good reason. The 8 MB work area comes from `kmalloc` (not static memory) and is
  wiped and freed afterwards.

### Random numbers — `crypto_random`
* **What:** unpredictable bytes for keys, salts and nonces.
* **How:** the CPU's timing jitter, keyboard/mouse timing, timer ticks and RDRAND (if the CPU has it)
  are mixed with BLAKE2b into a key; ChaCha20 turns the key into output, and the key is replaced after
  every call ("fast key erasure"), so old outputs stay secret even if the state leaks later.
* **Honest limits:** a computer in an emulator has little real randomness. We cannot measure how many
  bits we really get, so we never claim a number. The worst case is a freshly booted, idle,
  scripted VM without RDRAND (QEMU's default CPU has none): an attacker who knows exactly how it was
  started may be able to guess the first outputs. With a real keyboard/mouse in use, real hardware or
  `-cpu host` (RDRAND) it is much better. For long-lived keys, let the user type or move the mouse
  first (`crypto_entropy_info` counts the events) and/or add more with `crypto_random_add`.
  Output can never be better than the entropy that went in.
* **Never:** use `ticks`, `rand()`-style generators or the clock to make keys or nonces.

### `crypto_equal` and `crypto_secure_wipe`
* **`crypto_equal(a, b, n)`** compares secrets (tags, hashes, keys) in *constant time*. A normal
  `memcmp` stops at the first difference, and measuring how long it took can reveal secret bytes
  ("timing attack"). Never compare secrets with `==`, `memcmp` or `strcmp`.
* **`crypto_secure_wipe(p, n)`** zeroes memory in a way the compiler may not optimise away (a plain
  `memset` on a variable that is never read again is often deleted). Wipe keys, passwords and
  decrypted data when you are finished with them.

"Constant time" also applies to the library itself: Monocypher avoids secret-dependent branches
and memory lookups. Things that depend on *public* data (lengths, formats, whether a tag matched)
may of course take different paths.

## The vault (`vault_seal` / `vault_open`)

A vault is a buffer (for example a file's contents) encrypted with a password.

```c
uint8_t sealed[len + VAULT_OVERHEAD];
int n = vault_seal(plain, len, "my password", sealed);   // n == len + 68, or a negative error
...
int m = vault_open(sealed, n, "my password", plain_out); // m == len, or a negative error
```

Errors: `VAULT_ERR_MEMORY (-1)` not enough heap for Argon2, `VAULT_ERR_FORMAT (-2)` not a vault or
unsupported parameters, `VAULT_ERR_AUTH (-3)` **wrong password or the data was damaged/changed**
(these two cases cannot be told apart, on purpose).

### On-disk format (version 1)

All numbers are little endian. Total size = plain length + 68 bytes.

```
offset  size  field
     0     4  magic        "XVLT"  (58 56 4C 54)
     4     1  version      1
     5     1  kdf          1 = Argon2id (1 lane)
     6     1  passes       Argon2 passes (default 8; 1..16 accepted)
     7     1  reserved     0
     8     4  memory_kib   Argon2 memory in KiB (default 8192; 8..65536 accepted)
    12    16  salt         random, from crypto_random
    28    24  nonce        random, from crypto_random (XChaCha20 nonce)
    52   len  ciphertext   XChaCha20 encryption of the plain data (same length)
52+len    16  tag          Poly1305 tag over header + ciphertext
```

* Key = `Argon2id(password, salt, memory_kib, passes, lanes=1)` → 32 bytes.
* Encryption = XChaCha20-Poly1305 with that key and the nonce above.
* The **whole 52 byte header is the associated data**, so it is authenticated: an attacker cannot
  change the salt, nonce or lower the Argon2 cost without the tag check failing.
* `vault_open` refuses nonsense parameters (memory above 64 MB, more than 16 passes), so a hostile
  file cannot make the kernel allocate gigabytes.
* A fresh salt and nonce are made on every `vault_seal`, so sealing the same data twice gives
  different output.
* **What it does not hide:** the length of the data (plus 68), and that it *is* a vault.
  It does not protect a password that is weak, a keylogger, or data left in RAM after opening
  (wipe your buffers with `crypto_secure_wipe`).
* **Never** change a vault in place and re-seal it with the same nonce. `vault_seal` always makes a
  new random nonce, which is why that is safe — do not write a "faster" variant that reuses one.
* Changing the format later: increase `version`, keep reading version 1.

## API cheat sheet (`gfx_crypto.h`)

```c
crypto_hash(out32, data, len);                      crypto_hash_keyed(out32, key, klen, data, len);
crypto_random(buf, n);                              crypto_random_add(data, n);
crypto_lock(out, plain, len, key32, nonce24, ad, ad_len);          // out = len + 16 bytes
crypto_unlock(plain, in, in_len, key32, nonce24, ad, ad_len);      // 0 ok, -1 bad
crypto_dh_keypair(secret32, public32);              crypto_dh_session_key(key32, my_secret, my_public, their_public);
crypto_sign_keypair(secret64, public32);            crypto_sign(sig64, secret64, msg, len);
crypto_sign_verify(sig64, public32, msg, len);      // 0 = valid
crypto_password_hash(out32, pw, pw_len, salt16, CRYPTO_PW_KIB, CRYPTO_PW_PASSES);
crypto_equal(a, b, n);                              crypto_secure_wipe(p, n);
vault_seal(plain, len, "password", out);            vault_open(in, in_len, "password", out);
```

The rest of Monocypher (streaming BLAKE2b, SHA-512, HKDF, raw ChaCha20 …) can be used directly by
including `gfx_crypto.h`, which pulls in the Monocypher headers.

## Self test: what `cryptotest` checks

| Line | Official vectors |
|---|---|
| BLAKE2b | RFC 7693 appendix A (`"abc"`), plus BLAKE2b-256 and streaming == one-shot |
| ChaCha20-Poly1305 | RFC 8439 sections 2.5.2 (Poly1305) and 2.8.2 (AEAD), decrypt, tamper rejected |
| XChaCha20-Poly1305 | draft-irtf-cfrg-xchacha A.3.1, flipped ciphertext/tag/ad/nonce all rejected |
| X25519 | RFC 7748 section 5.2 and the Alice/Bob example of 6.1, all-zero peer key refused |
| Ed25519 | RFC 8032 section 7.1 tests 1–3: key from seed, exact signature, verify, damaged signature refused |
| Argon2id | RFC 9106 section 5.3 (32 KiB, 4 lanes, with secret and associated data) |
| Random | sanity only: two outputs differ, 4096 bits roughly half ones. **Not a randomness proof.** |
| Constant-time compare + wipe | correct yes/no answers, wiped memory is zero |
| Vault | round trip, wrong password, flipped byte (data and header), truncated and wrong-magic files |
| Password hash | the real 8 MB cost works from the kernel heap, and is timed |

## Memory and size

* Static memory (BSS) used by the library: about 0.65 KB. The Argon2 work area is taken from
  `kmalloc` only while hashing (8 MB by default; the heap is about 27 MB) and wiped before `kfree`.
* Code + data added to the kernel image: about 40 KB (the budget was 45 KB).
* The kernel is single core with timer-driven task switching, so the random generator briefly turns
  interrupts off while it updates its state. Everything else in the library keeps its state in the
  caller's buffers and is safe to call from different tasks.

## Known gaps (be honest about them)

* Entropy: see "Random numbers" above. No hardware RNG in the default QEMU CPU; the quality is
  unmeasured. Do not rely on it for long-lived secrets on an idle freshly booted VM.
* Constant-time behaviour comes from Monocypher's design and the compiler. It has not been
  re-verified for XIE's `-Os` build with a tool such as ctgrind/dudect.
* The library has not been audited as a whole. Monocypher itself has had an independent audit (Cure53,
  2017, of an older version) and extensive testing; the glue code (`gfx_crypto.cpp`) and the vault format
  are new, small, and tested only by `cryptotest`.
* Secrets can still sit in RAM after use in places we do not control (stack leftovers, caller buffers).
  There is no swap file, but there is also no memory protection between tasks yet.
* TLS 1.3, certificates and the HKDF key schedule are in gfx_tls*.cpp (see docs/security.md, "HTTPS / TLS 1.3"). No VPN code yet.
* The vault format has no "key file" or multiple-password support, and hides neither length nor existence.
* Argon2 uses 1 lane (no parallelism), and the default cost (8 MB, 8 passes) was tuned for QEMU's speed.
  On faster machines you may want to raise it; the cost is stored in the header, so old vaults still open.
