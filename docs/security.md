# XIE security: what is really built (and what is not)

Honest status, December 2026. Nothing here is "unhackable". This is a hobby OS: it has real protections, and real gaps.

## Built and tested
| Protection | What it stops | Where |
|---|---|---|
| Ring 3 sandbox for Terminal programs | A program touching kernel memory, I/O ports, `cli`/`hlt`, bad pointers in system calls | `kernel_sec.asm`, `kernel.cpp` (syscalls), `evil.cpp` (8 attack tests) |
| Argon2id log-on passwords | Offline guessing of profile passwords (slow, memory-hard, random salt per profile) | `gfx_logon.cpp` |
| Log-on lockout | Fast online guessing: 3 wrong tries, then 1, 2, 4 ... 32 s waits | `gfx_logon.cpp` |
| Stack canary (`-fstack-protector-strong`) | Buffer overflows that overwrite a return address: the OS reboots instead | `build.sh`, `kernel.cpp` (`seed_canary`) |
| Always-on paging, read-only kernel code | Bugs/attacks rewriting the kernel's instructions; NULL pointer use | `kernel.cpp` (`build_page_tables`), `kernel_sec.asm` (`paging_on`) |
| Encrypted files (`lock` / `unlock`) | Reading a file without its password (XChaCha20-Poly1305, key from Argon2id) | `kernel.cpp` (`vault_cmd`), `gfx_crypto.cpp` |
| Crypto library (Monocypher) | Self-tested with official test vectors (`cryptotest`) | `gfx_crypto.cpp` |
| Browser: no JavaScript, no cookies, https-only by default | Most web attacks | `gapp_browser.cpp`, `gfx_web.cpp` |

## NOT built yet (be honest with yourself about these)
* **Most GUI apps run in ring 0.** The part of the browser that reads web pages now runs in ring 3 (see "Browser sandbox"), but the windows, editor and other apps still run in ring 0. Moving them needs a full drawing/system-call API.
* **No ASLR.** Code addresses are fixed. (NX is built: see "NX" below. It needs a CPU with PAE + NX; every PC since about 2005 has it. Without it XIE falls back to the older paging and says so in `security`.)
* **TLS is limited.** `https://` works (TLS 1.3, ChaCha20-Poly1305 only), but servers that only offer older TLS or AES-GCM are refused, there is no revocation checking, and the TLS code runs in ring 0 (it is fuzzed, see below).
* **No VPN.** (There is a firewall: see below.)
* **Disk is not encrypted as a whole.** Only files you `lock`. `lock` deletes the original, but FAT does not wipe the old bytes.
* **The canary is seeded early in boot** with limited entropy (cycle counter + CSPRNG state).
* Real-PC USB boot is still untested on hardware.

## Next steps, in order of value
1. VPN (WireGuard-style). 2. 64-bit decision. 3. Other GUI apps in ring 3. 4. Whole-drive encryption. 5. More TLS ciphers (AES-GCM) if sites need them.

## Fuzz testing (December 2026)
Parsers for untrusted data were fuzzed on a PC build with AddressSanitizer + UBSan: PNG (1M+ runs), JPEG, URLs, HTTP responses, HTML, network packets (ARP/IP/ICMP/UDP/DHCP/DNS/TCP) and FAT32 volumes.
Found and fixed: 3 memory-safety bugs in the JPEG decoder (bad Huffman tables, bad marker lengths, oversize DC values), a hang on a corrupt FAT32 volume (now the volume geometry is checked at mount), and integer-overflow checks in the BMP loaders.
This lowers risk. It does not make XIE unbreakable: no OS is. Still missing: VPN, GUI apps in ring 3, ASLR.

## Browser attack testing (December 2026)
`tools/evilweb.py` is a deliberately hostile web server (run it on the PC, then open `http://10.0.2.2:8080/<page>` in XIE's Web app inside QEMU).
It sends: redirect loops and ever-growing redirects, redirects to `file://` and `javascript:`, endless bodies, a page that drips one byte every 4 seconds, a 5 MB header, a header with no end, 200,000 nested tags, 50,000 nested tables, 400 pictures, a picture that claims to be 60,000 x 60,000, meta-refresh loops, 50 iframes, `<script>` and password forms, format-string text, a 70 KB link, binary garbage, NUL bytes, an invalid status line and a connection reset.
Found and fixed:
- A slow-drip server could freeze the whole OS indefinitely (the idle timer reset on every byte). Downloads now stop after 15 seconds in total.
- A page with hundreds of pictures froze the screen for ~36 seconds (and thousands for minutes). A page may now only try 24 extra downloads and spend 20 seconds on them.
Already safe: redirect loops stop after 5 hops, `file://` and `javascript:` redirects are refused, pages over 2 MB are refused, scripts are never run, forms cannot send anything, iframes are never loaded.

## Checked against "Top 10 issues with newer operating systems"
| # | Issue | XIE |
|---|-------|-----|
| 1 | Security vulnerabilities | Fuzzed parsers, stack canary, read-only kernel, Argon2id log-on, encrypted vault. Not unbreakable: GUI apps still run in ring 0, NX is on but there is no ASLR, TLS only 1.3. |
| 2 | Privacy | No telemetry. Measured with a packet capture: in 80 seconds of use (log-on, Assistant chat) the only traffic was 2 DHCP requests to get an address. Not even DNS. |
| 3 | Performance | No background services. The only periodic work is a clock tick, network polling and the music visualizer (20 times a second while a song plays). |
| 4 | Compatibility | Honest weak spot: XIE runs only its own apps. By design, nothing old can break. |
| 5 | Forced updates | None. XIE never updates itself or contacts a server. (The other side: you must install security fixes yourself.) |
| 6 | AI integration | The Assistant is a small offline rule-based program. It uses no network and sends nothing anywhere (confirmed by the capture). |
| 7 | Bloatware | 14 apps, all part of XIE. Nothing third-party, no ads, no trial software. |
| 8 | Battery drain | The CPU sleeps (hlt) between events. Wake-ups: 1 per second idle, 5 per second while music plays. |
| 9 | Bugs and instability | Fuzzing, the XIE STOP screen shows what failed instead of a blank hang, and every download has a time limit. |
| 10 | Hardware requirements | 64 MB of RAM, any x86 PC (or QEMU), no GPU needed. |

## Log-on and system-call review (December 2026)
- The log-on screen read `/System/profiles.dat` from the drive and trusted parts of it. Names are now forced to end and avatar numbers checked after loading.
- The system-call door (`int 0x80`) was reviewed: only `print` takes a pointer, and it checks every byte against the program's own memory (attack 7 proves it). The others take plain numbers.
- Spurious interrupts (the interrupt controller sometimes raises IRQ 7 or 15 with nothing behind it) used to end on the red STOP screen. They are now ignored.
- All 8 `evil` attacks were re-run on the final memory map: each one stops only the program.
- Known limits: the profiles file sits on the drive in clear text, so someone who can write to the drive can edit or delete it and reset a password (whole-drive encryption would fix that). The 3-attempts lock-out counter is kept in memory, so a reboot clears it. Each guess still costs a 4 MB, 4-pass Argon2id computation.

## Firewall (December 2026)
XIE's network code is "default deny": it never listens on any port, so nobody can connect to it. A packet-level attack test (a fake network wired to XIE's network card) sent 23 kinds of unsolicited packets plus a 300-packet SYN flood. XIE replied to none of them. The only replies were the ARP answers a network needs to work at all.
Tested: ping, TCP SYN to ports 22/80/445/3389, stray ACK/FIN, UDP to 53/67/68/123/1900/5353, a forged DHCP answer with the wrong id, IP fragments, packets from 127.0.0.1, from XIE's own address ("land" attack) and from 255.255.255.255, a length field that lies, random garbage, a cut-off TCP header, "I am the gateway" ARP claims and an unsolicited ARP reply.
Changed in this round:
- XIE no longer answers pings (an answer tells a scanner that a machine is there). It can still ping others.
- Impossible source addresses (127.x, 0.x, 240+, our own address) are dropped.
- Random numbers for TCP sequence numbers, DNS ids and port numbers now come from the ChaCha20 generator (before: a small xorshift generator that can be worked out from a few observed values).
- An ARP *request* can no longer change what XIE knows about the router or the DNS server.
Still true: anyone on the same local network can still forge ARP, and plain `http://` pages are still unencrypted (they show a warning first); `https://` pages are encrypted.

## Browser sandbox (December 2026)
The code that reads a web page (HTML, CSS, PNG, JPEG) is the most exposed code in XIE, because strangers write the pages. It now runs as a separate **renderer program in ring 3**, inside a fixed 24 MB box (64 MB to 88 MB of RAM, so XIE needs `-m 128`).

* The CPU, not a promise, keeps it in the box: the box has its own page tables where only those six 4 MB pages are user memory. The kernel, the screen, the drive and other programs are invisible to it.
* The renderer has no network or disk code at all (the linker throws it away). It talks to the kernel through a mailbox and two system calls: "download this picture/style sheet" and "was this address visited". Any other system call kills it.
* The kernel checks every download request: same site only, at most 40 files, 3000 ticks, and the bytes may only land inside the renderer's own heap. Everything the renderer returns (numbers, texts) is range-checked and cleaned; its pixels are only copied to the screen with a bounded copy.
* The renderer has its own stack canary, new and random for every command. A watchdog stops it after 20 seconds of ring 3 CPU time.
* If it crashes or is stopped, the browser shows "The page renderer was stopped" and the next page starts a fresh renderer.

Tested with a special **attack build** of the renderer, which behaves like a renderer an attacker has taken over (each test is a page address that contains `sbxtest=N`):

| Attack from inside the renderer | Result |
|---|---|
| write to kernel code | page fault, renderer stopped |
| read the page tables | page fault, renderer stopped |
| loop forever | watchdog stopped it |
| forbidden system call | stopped |
| stack overflow | canary caught it, stopped |
| privileged instruction (`cli`) | stopped |
| talk to hardware (`out`) | stopped |
| change CR3 (page tables) | stopped |
| fake download request pointing at kernel memory | stopped |
| ask the kernel to download INTO kernel memory | kernel refused, renderer stopped |

After every attack the next normal page loaded and the OS stayed responsive. The normal renderer produces pictures pixel-identical to the old ring 0 browser, and all the hostile pages from the browser attack tests (deep nesting, huge images, many images, frames, binary, NULs, endless pages) still end safely. Build the attack renderer yourself with `SBX_EXTRA=-DSBX_TEST bash build.sh` (never ship that one).

## HTTPS / TLS 1.3 (December 2026)
`https://` now works. Everything is XIE's own code on top of the Monocypher crypto it already had (`gfx_tls.cpp`, `gfx_tls_prim.cpp`, `gfx_tls_x509.cpp`, `gfx_tls_roots.cpp`).

* **What it does:** TLS 1.3 only, one cipher suite (ChaCha20-Poly1305 + SHA-256), X25519 key exchange. The server's certificate chain is checked up to a built-in list of 47 certificate authorities (`tools/mkroots.py` builds the list from the Mozilla bundle; edit it there). Signatures: RSA (up to 4096 bit) and ECDSA P-256/P-384. Every certificate must be inside its dates, helper certificates must be allowed to be CAs (basicConstraints, keyUsage, pathLen), the leaf must be for the site name (subjectAltName, simple `*.` wildcards), and any "critical" extension XIE does not understand makes the certificate unacceptable.
* **No click-through.** A bad certificate, a wrong name, an expired certificate or a broken handshake means the page does not load. A page cut off by an attacker is refused too (it must end with close_notify or match its Content-Length).
* **What it does NOT do (honest list):** TLS 1.2 and older (the server is refused with a clear message), AES-GCM suites, session resumption, client certificates, revocation checks (CRL/OCSP), certificate transparency, name constraints (such certificates are refused), HTTP/2. The date comes from the PC clock; if it is wrong every certificate looks expired. The TLS code runs inside the kernel (ring 0), unlike the page reader.

**Tests**
| Test | How | Result |
|---|---|---|
| SHA-256/384, HMAC, HKDF, RSA PKCS#1 and PSS, ECDSA | `python3 tools/tls_prim_test.py` against OpenSSL / Python, good and tampered | all pass |
| Certificate chains (RSA/EC mixes, 6 combinations) and 25 attacks: wrong name, expired, forged signature, fake CA with the same name, intermediate that is not a CA, pathLen, critical unknown extension, wrong EKU, no SAN, bit flips | `python3 tools/tls_x509_test.py` | all pass |
| Full TLS 1.3 handshake and 100,000 byte echo against a real OpenSSL server (RSA, P-256, P-384 certificates), plus refusal of wrong host, no trusted root, missing intermediate, expired, copied certificate, TLS 1.2-only server | `python3 tools/tls_client_test.py` | all pass |
| Fuzzing with ASan/UBSan: 300,000 mutated certificates, 48,000 handshakes against a fake server that does the real key exchange and sends mutated encrypted messages | `tools/tls_fuzz.cpp` | no crash, no leak |
| Inside XIE (QEMU) against local HTTPS servers with a test authority: good page with green lock; wrong name, expired, untrusted authority, TLS 1.2-only server and a cut-off page are all refused with a clear message | test build only | all pass |

## NX: data can not be run as code (December 2026)
**What:** XIE now uses PAE paging (64-bit page table entries) and turns on the CPU's NX ("no execute") bit. Every page is marked not-executable unless it is on this short list:
* the kernel's own code (read-only + executable),
* the 4 KB page of the BIOS disk helper at 0x7000 (read-only + executable; its working variables moved to a data page),
* the first page of a Terminal program's window (its code: read-only + executable for ring 3),
* the page-reader's code pages inside its box (read-only + executable for ring 3; the end of the code is written into `sbx_layout.h` by `build.sh`, which also refuses to build if data would share a code page).

Stacks, the heap, downloaded pages, pictures, program data and the page tables themselves can no longer be executed, and no page is both writable and executable. So a bug that lets an attacker write bytes into memory no longer lets them run those bytes.

**How it is tested (QEMU):**
| Test | Result |
|---|---|
| Terminal program runs code from its stack | stopped: "tried to RUN code it may not run (NX)" |
| Terminal program runs code from its data pages | stopped (NX) |
| Terminal program changes its own code | stopped (write to a read-only page) |
| the 8 older evil-program attacks | still stopped |
| Page reader runs code from its stack / heap | stopped, renderer restarts |
| Page reader changes its own code | stopped |
| Page reader reads the new page tables | stopped |
| the 11 older sandbox attacks | all still stopped, normal pages load afterwards |
| BIOS disk helper (boot from a USB-style image) | still works (AH=0, no carry) with PAE on |
| normal browsing, pictures, hello / countdown / guess programs | pixel-identical to before |

**Limits:** the kernel itself is still one big ring-0 program (NX stops injected code, not bugs that re-use existing kernel code: that needs ASLR and a smaller kernel). The page tables are writable by the kernel (read-only tables are a later step).
