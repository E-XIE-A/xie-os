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
* **GUI apps run in ring 0.** A bug in the browser or editor can take over the whole OS. Moving them to ring 3 needs a full drawing/system-call API.
* **No NX / ASLR.** 32-bit non-PAE paging has no "no-execute" bit; code addresses are fixed.
* **No TLS.** `https://` pages are refused (nothing is sent). Plain `http://` works after a warning. Writing TLS means certificate checking, which is a big, security-critical job.
* **No VPN, no firewall.**
* **Disk is not encrypted as a whole.** Only files you `lock`. `lock` deletes the original, but FAT does not wipe the old bytes.
* **The canary is seeded early in boot** with limited entropy (cycle counter + CSPRNG state).
* Real-PC USB boot is still untested on hardware.

## Next steps, in order of value
1. GUI apps in ring 3. 2. TLS 1.3 with certificate checks. 3. Whole-drive encryption. 4. WireGuard-style VPN. 5. PAE + NX.

## Fuzz testing (December 2026)
Parsers for untrusted data were fuzzed on a PC build with AddressSanitizer + UBSan: PNG (1M+ runs), JPEG, URLs, HTTP responses, HTML, network packets (ARP/IP/ICMP/UDP/DHCP/DNS/TCP) and FAT32 volumes.
Found and fixed: 3 memory-safety bugs in the JPEG decoder (bad Huffman tables, bad marker lengths, oversize DC values), a hang on a corrupt FAT32 volume (now the volume geometry is checked at mount), and integer-overflow checks in the BMP loaders.
This lowers risk. It does not make XIE unbreakable: no OS is. Still missing: TLS/VPN/firewall, GUI apps in ring 3, NX/PAE.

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
| 1 | Security vulnerabilities | Fuzzed parsers, stack canary, read-only kernel, Argon2id log-on, encrypted vault. Not unbreakable: GUI apps still run in ring 0, no NX/ASLR, no TLS. |
| 2 | Privacy | No telemetry. Measured with a packet capture: in 80 seconds of use (log-on, Assistant chat) the only traffic was 2 DHCP requests to get an address. Not even DNS. |
| 3 | Performance | No background services. The only periodic work is a clock tick, network polling and the music visualizer (20 times a second while a song plays). |
| 4 | Compatibility | Honest weak spot: XIE runs only its own apps. By design, nothing old can break. |
| 5 | Forced updates | None. XIE never updates itself or contacts a server. (The other side: you must install security fixes yourself.) |
| 6 | AI integration | The Assistant is a small offline rule-based program. It uses no network and sends nothing anywhere (confirmed by the capture). |
| 7 | Bloatware | 14 apps, all part of XIE. Nothing third-party, no ads, no trial software. |
| 8 | Battery drain | The CPU sleeps (hlt) between events. Wake-ups: 1 per second idle, 5 per second while music plays. |
| 9 | Bugs and instability | Fuzzing, the XIE STOP screen shows what failed instead of a blank hang, and every download has a time limit. |
| 10 | Hardware requirements | 64 MB of RAM, any x86 PC (or QEMU), no GPU needed. |
