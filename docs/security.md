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
* **Most GUI apps still run in ring 0.** The part of the browser that reads web pages runs in ring 3 (see "Browser sandbox"), and so do Notepad, Calculator, Clock, Paint, Minesweeper, Help, Pictures, Code, Files and Photo Lab (see "GUI apps in ring 3" below). The other apps (Media, Video, Settings, Task Manager, System Properties, Assistant, Terminal ...) still run in ring 0, one by one they will move.
* **No ASLR.** Code addresses are fixed. (NX is built: see "NX" below. It needs a CPU with PAE + NX; every PC since about 2005 has it. Without it XIE falls back to the older paging and says so in `security`.)
* **TLS is limited.** `https://` works (TLS 1.3 with ChaCha20-Poly1305 or AES-128-GCM), but servers that only offer older TLS or AES-256 are refused, there is no revocation checking, and the TLS code runs in ring 0 (it is fuzzed, see below).
* **No VPN.** (There is a firewall: see below.)
* **Disk is not encrypted as a whole.** Only files you `lock`. `lock` deletes the original, but FAT does not wipe the old bytes.
* **The canary is seeded early in boot** with limited entropy (cycle counter + CSPRNG state).
* Real-PC USB boot is still untested on hardware.

## Next steps, in order of value
1. VPN (WireGuard-style). 2. 64-bit decision. 3. The other GUI apps in ring 3 (Notepad, Calculator, Clock, Paint, Minesweeper, Help, Pictures, Code and Files are done). 4. (done) Whole-drive encryption and passwd: see docs/drive-encryption.md. 5. AES-256-GCM (SHA-384) only if sites need it.

## Fuzz testing (December 2026)
Parsers for untrusted data were fuzzed on a PC build with AddressSanitizer + UBSan: PNG (1M+ runs), JPEG, URLs, HTTP responses, HTML, network packets (ARP/IP/ICMP/UDP/DHCP/DNS/TCP) and FAT32 volumes.
Found and fixed: 3 memory-safety bugs in the JPEG decoder (bad Huffman tables, bad marker lengths, oversize DC values), a hang on a corrupt FAT32 volume (now the volume geometry is checked at mount), and integer-overflow checks in the BMP loaders.
This lowers risk. It does not make XIE unbreakable: no OS is. Still missing: VPN, most GUI apps in ring 3, ASLR.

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
- Known limits: the profiles file sits on the drive in clear text, so someone who can write to the drive can edit or delete it and reset a password (whole-drive encryption now hides the copy on the data drive, but the copy on the boot disk is still plain: both are Argon2id hashes). The 3-attempts lock-out counter is kept in memory, so a reboot clears it. Each guess still costs a 4 MB, 4-pass Argon2id computation.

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

* **What it does:** TLS 1.3 only, two cipher suites (ChaCha20-Poly1305 and AES-128-GCM, both with SHA-256; XIE offers ChaCha20 first), X25519 key exchange. The server's certificate chain is checked up to a built-in list of 47 certificate authorities (`tools/mkroots.py` builds the list from the Mozilla bundle; edit it there). Signatures: RSA (up to 4096 bit) and ECDSA P-256/P-384. Every certificate must be inside its dates, helper certificates must be allowed to be CAs (basicConstraints, keyUsage, pathLen), the leaf must be for the site name (subjectAltName, simple `*.` wildcards), and any "critical" extension XIE does not understand makes the certificate unacceptable.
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

### AES-128-GCM (added December 19, 2026)
Every TLS 1.3 server must support `TLS_AES_128_GCM_SHA256`, so XIE now offers it next to ChaCha20 (`gfx_tls_aes.cpp`, own code). It uses **no lookup tables**: the AES S-box is computed with arithmetic, and the GHASH multiplication is done bit by bit, so nothing about the key leaks through the CPU cache (a hostile page reader could otherwise try to watch the cache after the kernel decrypts). Tag is checked before decrypting. Tests: `tools/tls_aes_test.py` (NIST vector + 678 checks against OpenSSL, damaged tags / data / headers / nonces all refused), `tools/tls_suite_test.py` (real `openssl s_server` offering only one suite: ChaCha20 loads, AES-128-GCM loads, AES-256-only refused), the full client test again, 35,000 more fuzzed handshakes (half with AES), and a 241 KB page loaded over AES-128-GCM inside XIE (QEMU).

### Cross-signed roots and the certificate error page (December 19, 2026)
Many real sites send a copy of a big root (USERTrust, COMODO ...) that is *cross-signed* by an older root (AAA Certificate Services), so the chain does not end at a root XIE has under that name. XIE now accepts a chain when one of the helper certificates the server sent has the same **public key** as a trusted authority (the key is the trust anchor; the name is only a label). That helper must still be a real CA, inside its dates, and the certificate below it must be signed by it. Tests added in `tools/tls_x509_test.py`: accepted when the cross copy is sent, refused when it is missing, refused with the same name but another key, refused when the copy is not a CA, refused when the signature below is wrong. When a chain does not lead to a trusted authority, the error page now lists the chain the server sent ("subject by issuer", cleaned of odd characters) so the missing authority can be identified.

## Whole-drive encryption and passwd (December 19, 2026)
`passwd` changes the log-on password. `driveenc on` encrypts the separate data drive with AES-128-XTS (own bitsliced, table-free AES), keys sealed per account under Argon2id; the log-on password opens the drive automatically. Full description, limits and tests: [drive-encryption.md](drive-encryption.md).

## GUI apps in ring 3 (December 19, 2026): Notepad is the pilot
**Why:** an app that reads files somebody sent you (a text, a picture) can have a bug; in ring 0 that bug is a takeover of the whole computer. In ring 3 it is only a broken app.

**How** (`ua.h`, `gfx_uapp.cpp`, `uapp_rt.*`, `uapp_notepad.cpp`, `gapp_notepad_r3.cpp`):
* The app runs in its own 4 MB box (96-100 MB, its own page tables like the browser renderer, so the renderer and the app can not see each other). Its program code is read-only + executable, everything else is writable + NOT executable (NX).
* It has **no** access to the screen, disk, network, ports, keys or other apps. The kernel sends it events (key, click, redraw, once a second, open this file) one at a time; between events its variables stay in the box.
* It draws by writing **draw commands** (fill, text, gradient ...) into its mailbox. The kernel checks every number, cuts every rectangle to the app's own window, bounds every text, and draws. The app's code is the old Notepad code, almost unchanged: the drawing functions have the same names, they just write commands.
* It has only these system calls: text width, file size, read a file, write a file (missing folders are made), "is there a drive". Everything else stops the app. File rules (checked by the kernel, not the app): the name must start with `/`, no `.` or `..` parts, **nothing under `/System`** (log-on data, settings), buffers must lie inside the box (reads can't overwrite the app's own code), writes at most 1 MB.
* If the app breaks a rule, crashes, overflows its stack (canary), or computes for more than 3 seconds in one event, only the app is stopped. Its window shows what happened and "click to start Notepad again".
* Fallback: if the PC has no PAE/NX or less than 100 MB of RAM (or the app does not start), the old in-kernel Notepad is used so nothing is lost.

**Tests (QEMU, with a special build `UA_EXTRA=-DUA_TEST` where a "compromised" Notepad attacks when you type a capital letter):** run code from the stack (NX), change its own code, read the kernel, read the browser sandbox's box, write the page tables, loop forever (watchdog), a forbidden system call, ask the kernel to put a file into kernel memory / write kernel memory into a file ("bad file buffer"), open `/Documents/../System/profiles.dat`, read `/System/profiles.dat`, write `/system/evil.txt` (all three refused without a crash), press the keyboard-controller reset button (port I/O: protection fault), `cli`, `mov cr3`, stack overflow (canary), hostile draw commands (huge numbers, texts past the end of the pool, unknown commands, a lying command count: ignored, window keeps working). Every one of them ended with only the app stopped (or the request refused) and a working Notepad after one click. The normal build draws every pixel exactly like the old in-kernel Notepad (screenshot comparison: identical except the clock), and Save As / New / Open round-trip a file through the kernel's file calls. The browser renderer and the Terminal's ring 3 programs still pass their attack tests.

**Limits:** one app box (one ring 3 app at a time); the app still decides what to show, so a compromised Notepad can lie in its own window or read/write the files you can reach through it (it has the Notepad's powers, not the computer's). The other apps are not moved yet.

### Update: many apps at the same time, six apps moved (December 19, 2026)
* **One box per app.** There are now 6 app boxes (4 MB each, real memory 96-120 MB, so the PC needs `-m 128` like for the browser). Every app always sees its box at 96 MB, but the CPU page tables of box *k* point to different real memory, and every box has its own page tables. An app can not even *name* another app's memory: an address in the next box's range is simply not mapped for it (tested: a compromised Notepad reading and writing the next box dies with "page fault (forbidden memory)", the Calculator in that box keeps working).
* **Boxes are given out when a window opens and taken back when it closes.** If all 6 are busy (or the PC has too little RAM / no NX) the old in-kernel version of that app is used.
* **Same source, two builds.** Calculator, Clock, Paint, Minesweeper and Help are the original app files. `build.sh` compiles them twice: once as before into the kernel (renamed `gapp_xxx_k`, used only as the fallback) and once for ring 3 against `uacompat/` headers, where every drawing call (`gfx_fill`, `gfx_text` ...) writes a draw command instead of touching the screen. `uapp_app.cpp` is the one generic `main` for them, `gapp_r3_apps.cpp` the generic window side. Notepad keeps its own port because it uses files.
* **More draw commands** (all checked by the kernel): pixel, vertical line, 3D bevel, horizontal gradient, bold text, transparency, big scaled characters, sprites and a stretched picture of pixels (the picture must lie inside the app's own box).
* **One more system call:** the date and time (for the Clock). The Calculator, Paint, Minesweeper and Help need nothing else.
* **Tests:** all six open at once (pixel-identical to the old in-kernel versions, only the taskbar clock differs), Paint drawing with the mouse, Minesweeper clicks, Notepad attack keys S and T (read / write the next app's box) refused, the browser sandbox and the Terminal's ring 3 programs still work.
* **Not moved yet:** Files, Pictures, Photo Lab, Code, Media Player and Video Editor need list-folder, delete/rename/copy, streaming file writes, audio and big picture decoding as safe system calls; Settings, Task Manager, System Properties and the Assistant read or change the state of the computer itself and need their own small, checked calls; Terminal and Snake are text-mode.

## GUI apps in ring 3, part 2: Pictures, Code, Files (December 19, 2026)
* **New file calls** (all checked by the kernel; `ua.h`): read from an offset, list a folder (max 64 names, into the app's own box), make a folder, delete, rename, move, copy, drive size, set the wallpaper, and "open this file in another app". Every path must be absolute, printable, short, with no `.` or `..` part, and **nothing under /System** is reachable (the System folder is hidden in Files). Delete, rename and move refuse "/". Buffers must lie inside the app's own box (tested: listing, reading and wallpaper calls aimed at kernel memory are refused, only the app stops).
* **Open in another app** is not done by the app: it asks, the kernel waits until the app's event is over, then opens the window itself (Files -> Notepad / Code / Pictures / Media).
* **Wide box:** Pictures needs room for a decoded picture, so it gets two boxes in a row (8 MB). A wide box always starts on an even slot (0+1, 2+3, 4+5): at an odd slot the app saw a different mailbox than the kernel (found by testing, cause not yet understood; the rule avoids it). The safe viewer shows pictures up to 1280 x 880 and 1.5 MB; bigger or progressive JPEGs say "Cannot show this JPEG". The boot wallpaper is still decoded by the kernel.
* **Tests:** Calculator, Clock, Minesweeper, Paint, Help, Notepad, Pictures, Code and Files look pixel-identical to the old versions (only the clock differs); Files -> Pictures, Files -> Notepad, New folder work; a corrupt JPEG only breaks the picture; the Notepad attack keys S T U W Y Z all end with only the app stopped (U: 11 refused file calls and the app lives on); the browser sandbox page still renders.
* **Limits:** a ring 3 app has the powers of its own files (Files can delete what you can delete outside /System). Still in ring 0: Photo Lab, Media Player, Video Editor, Settings, Task Manager, System Properties, Assistant (Terminal and Snake are text-mode).

## GUI apps in ring 3, part 3: Photo Lab (December 20, 2026)
* Photo Lab reads pictures from outside (PNG, JPEG, BMP, layered .xlp), so a bug in a decoder used to be a takeover of the whole computer. Now the decoders (`gfx_png`, `gfx_jpeg`, the filters) run in a box with a **16 MB** space (four boxes in a row, starting on slot 0 or 2). A bad file can only stop Photo Lab.
* **Boxes of 1, 2 or 4 slots** (`span`): Pictures uses 2, Photo Lab 4. An app only sees the extra memory that belongs to it; the page tables of every other box stay supervisor-only.
* **Writing a file piece by piece** (needed for layered .xlp files, up to 4 MB x layers): three new calls, begin / data / end. The kernel keeps the open file and checks the name (same path rules: nothing under /System) and every piece (must lie inside the app's box, at most 8 MB). A file left open is closed when the app stops or restarts. One PNG or file write may now be up to 8 MB.
* The picture is drawn as one blit; layer thumbnails and the selection outline use few draw commands (the old code used one command per pixel, which would overflow the command list).
* **Tests:** the window looks like the old Photo Lab (only text that used to overflow the window edge is now cut); brush strokes; Save as PNG and Save as XLP wrote real files; PNG, JPEG, XLP open again; a corrupt JPEG shows a damaged picture and Photo Lab lives on; a too-big JPEG says so; attack keys: writing kernel memory into a file, a piece bigger than any box, writes under /System and a path with `..` are all refused or only stop the app.
* **Memory limit:** about 14 MB for pictures and undo steps; when it runs out Photo Lab says so (the undo list is shortened first).

## GUI apps in ring 3, part 4: Media Player and Video Editor (December 20, 2026)
* The sound card driver **stays in the kernel**. Apps only get checked calls: list the media library, read a piece of a media file (at most 1 MB, into the app's own box), and play / pause / seek / volume. Only the app that started a sound can stop it; the sound stops when its app stops or crashes. A buffer outside the app's box stops the app ("bad media buffer"); attack keys 1 (read media into kernel memory) and 2 (levels into its own code) both end that way.
* **The video player decodes in ring 3** (`gfx_video`, `gfx_jpeg`): a bad video file can only stop the Media Player. It uses 2 boxes (8 MB). The 50 ms timer sends it a tick so the picture moves.
* **Video Editor** (2 boxes) makes its own sound for the preview. It hands the sound to the kernel in pieces (a 256 KB window); the sound card takes it from there, silence if the app is late. Export streams to `/Videos/<name>.xvd` with the same checked write calls; one more call patches the first 512 bytes (the header) after the file is closed, and only for the file the app just wrote.
* While it plays or exports, an app can ask for about 20 redraws a second (a flag in its mailbox); otherwise it is only woken by clicks and the once-a-second tick.
* **Draw list:** 60000 commands (was 11000), the mailbox is about 260 KB.
* **Kernel space:** Photo Lab, Video Editor and Code no longer have a copy inside the kernel. If no box is free, they show "needs a free sandbox box". This keeps `kernel.bin` at about 974 KB of 992 KB.
* **Tests:** Video Editor looks like the old one; add clip, play (picture and sound, 1.5 MB of non-silent samples), export wrote a valid `.xvd` with a patched header, and the new file appears in the bin. Media Player: library, play, next, pause, visualizer, video, open from Files. Browser sandbox page still works.
* **Still in ring 0:** Terminal and Snake (text-mode). Every other graphical app runs in a box (part 6: the Assistant).

## GUI apps in ring 3, part 5: Settings, Task Manager, System Properties (December 20, 2026)
* One new checked call (`UAS_SYS`) gives these apps what they need and nothing more: a **snapshot** of the machine state (memory use, uptime, drive size, sound card, current volume / mouse speed / wallpaper), the list of open windows (name, icon, in front or not), and a few **settings** the user can change: volume 0..15, mouse speed 0..2, one of the 6 built-in wallpapers, the clock (year 2000..2099 and valid month/day/hour/minute) and a beep (100..4000 Hz, at most half a second). Every value is range-checked by the kernel; nonsense is refused and the app lives on.
* **Opening and closing windows** (Task Manager's End Task) is not done inside the app's event: the request goes into a small queue (4 entries) and the kernel carries it out from the desktop loop, so a window can end itself (Task Manager ending Task Manager) without the kernel touching memory that was just freed. Only valid app numbers are accepted. If an app is stopped, its queued requests are dropped.
* A buffer for the snapshot or the window icon must be 4-byte aligned and inside the app's own writable memory; anything else stops the app ("bad system buffer").
* **Tests:** the three windows look like the old ones (the sound card line says "not found" until the Media Player has started, in both versions); changing wallpaper, setting the clock, the volume bars and mouse speed work; End Task closes the chosen window; attack keys: `3` (snapshot into kernel memory) and `4` (window icon into the app's own code) stop only the app, `5` (nine nonsense values: volume 99, mouse 7, wallpaper 9, beep 1 Hz and 5000 hundredths, close app 500, open app -1, window 9999, an impossible date) are all refused and the app lives on. The older attack keys S T U W Y Z 1 2 V X still behave.
* **Small apps keep their old in-kernel copy** (about 18 KB) as a fallback, so the Task Manager can always be opened to free boxes even when all six are in use.

## GUI apps in ring 3, part 6: the Assistant (December 20, 2026)
* The Assistant reads what the user types and runs the rule engine (`gfx_assist_*`, about 95 KB of text parsing), so it now runs in its own box. It reaches the machine only through the checked calls: open / close / minimise a window, volume, mouse speed, wallpaper, beep, rename the assistant, files under the normal path rules, "open in another app", play music. The "security status" numbers are copied from the kernel before each answer (the app cannot change them).
* **Its box stays alive when the window is closed.** Reminders and timers ("remind me in 10 minutes") and the chat must keep working with the window closed, so closing the window only hides the box. The desktop loop sends it a tick every second; a reminder beeps and waits as a note until the window is opened again. This costs one of the six boxes from the first opening until shutdown. If the box is stopped while hidden, the kernel frees it.
* If no box is free, or the PC lacks PAE/NX or 128 MB, the Assistant shows "needs a free sandbox box" (there is no in-kernel copy any more).
* **Kernel space:** the apps' code is part of the kernel image either way, so moving the Assistant to ring 3 saved nothing by itself. Space came from building the apps that are not speed-critical for size (`-Os`: Assistant, Code, Files, Help, Notepad and the small system apps): `kernel.bin` is now about 981 KB of 992 KB.
* **Tests:** the window looks and answers like the old one (system report, security report, reminder with the window closed shows up when it is opened again, "open notepad" opens Notepad).

## TLS in its own box (December 20, 2026)
* **What moved:** the whole TLS 1.3 client (handshake, certificate chain and host-name checks, X25519, RSA / ECDSA signatures, ChaCha20-Poly1305 and AES-GCM record handling) no longer runs in the kernel. Each `https://` page load starts a fresh ring 3 box (2 boxes, 8 MB) with the code in `tls_app.bin`, and the box is freed when the page is done. A bug in any of those parsers can now only stop that one box; before, it ran with full kernel rights.
* **What the kernel still does:** DNS, opening the TCP connection and the firewall. The box gets exactly one connection (one handle) and two checked calls: `UAS_NET_SEND` and `UAS_NET_RECV` (1 to 16,700 bytes, buffer must be inside the box; refused if the box is not the secure-connection box or its 25-second deadline has passed) and `UAS_RANDOM` (1 to 256 random bytes). Waiting for the network does not count as the app's computing time.
* **What the kernel does not believe:** everything the box writes back (result code, length, page, error text) is checked: the length must match the result, fit the buffer and lie inside the box; the error text is cleaned to printable letters. Only the two failure codes the browser knows are passed on.
* **Trust limit (honest):** the box does the certificate checks, so a box that was taken over could claim a certificate is valid for that one connection. It still cannot touch the kernel, the disk, other apps or any other connection, and it only lives for one page.
* **Needs a free box:** if all six boxes are busy, the page shows "The secure connection needs a free sandbox box" (close an app and reload).
* **Tests (private test root and a local HTTPS server):** a small page loads with the lock; a 180 KB page loads (this found and fixed a limit that was too small for the largest TLS record); a certificate for another name is refused ("different web site name"). Attack keys in the test build: `6` (network bytes into kernel memory), `7` (send kernel memory out), `8` (random bytes into kernel memory) all stop the app ("bad network buffer", "bad random buffer"); `9` (good buffers from an app that is not the TLS box) is refused and the app lives on. Fixed on the way: system calls run with interrupts off, so waiting for the network froze the machine; the network calls now allow interrupts while they wait.
* **Kernel space:** `kernel.bin` 992,952 bytes of the 1,900,544 byte limit (raised from 1,015,808).

## New app: Beats, the beat maker (December 20, 2026)
* A drum machine and tone maker: 16 steps, six rows (Kick, Snare, Hat, Clap, Bass, Lead), tempo 60 to 200 BPM, three demo patterns. Click squares to switch them on; Bass and Lead squares cycle through five notes.
* It runs only in its own box (4 MB, no in-kernel copy) and needs no new system calls. **Save** and **Load** use the normal checked file calls to write and read one small file, `/Documents/beat.xbt` ("XBT1", tempo, 96 squares); Load checks the file's size, header, tempo and every square, so a damaged file can only give an empty or odd pattern, never a crash. It makes the sound itself (22050 Hz stereo, integer math, no tables) and hands it to the sound card through the same checked "feed" calls as the Video Editor preview. A bug in it can only stop Beats.
* While it plays it asks for 20 redraws a second (play marker and topping up the sound about two seconds ahead). Keep the window open while playing: a minimised window is not redrawn, so the sound runs out after about two seconds. Closing the window stops the sound. Changes to the pattern are heard after about two seconds; a tempo change restarts the loop.
* If the Media Player or Video Editor is playing, Beats says "Stop the Media Player first" (one sound at a time).
* Tests: window and Start menu entry look right; Play makes a steady beat (captured sound has the kick and snare rhythm, no more than 0.1% of samples at full scale), the marker follows the beat, Stop stops it.
* Kernel size: `kernel.bin` is about 1,005 KB of the 1,900,544 byte limit; about 890 KB of room is left.

### Fix: a page picture downloaded over https crashed the machine (December 20, 2026)
* **What happened:** the page renderer (ring 3) asks the kernel to download pictures. Over https that started the TLS box from inside the renderer's own request, and the box switch overwrote the one saved return point, stack and page tables the renderer needed. The renderer came back with the wrong page tables: red XIE STOP screen ("tried to RUN code it may not run (NX)", address 04000C61). It showed up on Wikipedia, which has pictures; `example.com` has none.
* **Fix:** the kernel now saves the return point, kernel stack, page tables and the watchdog / box flags before it runs the TLS box and puts them back afterwards (`user_ctx_save` / `user_ctx_restore`).
* **Tests (local HTTPS server):** a page with 300 pictures and 200 links loads (the kernel allows 40 extra files per page), a 301 redirect is followed, a page over 2 MB is refused cleanly ("The page is too big"), repeated loads work.

## SMEP (December 2026)
On CPUs that offer it (CPUID.7:EBX bit 7) XIE sets CR4.SMEP right after paging is on: the kernel (ring 0) can no longer run code from a page marked "user", so a bug that makes the kernel jump into an app's memory is stopped by the CPU. The `security` command shows whether it is on. Works in both the 32-bit and the 64-bit kernel; tested in QEMU with `-cpu max` (boot, desktop, apps).

## Read-only tables and SMAP (added Dec 20)

**Read-only interrupt table and segment table.** The IDT (which tells the CPU where each interrupt goes) and the GDT
(which describes the kernel and app segments) each sit in a 4 KB page of their own. Right after boot the kernel marks
those two pages read-only. A bug or an attacker with a write somewhere in the kernel can no longer redirect an interrupt
or edit a segment. The "accessed" bit of each descriptor is set from the start, because the CPU would otherwise try to
write it into the GDT. `security` prints "Read-only tables".

**SMAP.** CR4 bit 21 (CPUID.7:EBX bit 20). The kernel can not read or write a page marked "user" by accident. The
only places that touch app memory on purpose are the system calls of terminal programs and of the renderer sandbox;
they switch SMAP off for the length of the call (the AC flag, `stac`/`clac`) and `smap_close()` switches it on again,
also when a program is stopped in the middle of a call. All GUI app system calls reach the app through the kernel's own
mapping and run with SMAP on. Needs a CPU with SMAP (QEMU: `-cpu max`).

## Connection log, kill switch and outbound rules (December 2026)
`netlog` shows every lookup, ping and connection (who, where, bytes, result); `netblock on` is a kill switch; web pages are refused private, local and reserved addresses, and names that resolve into your network. Details and tests: `docs/network.md`.
