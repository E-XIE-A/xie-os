# XIE 64-bit plan

Written December 20, 2026. **Status: Stage 0, Stage 1 and Stage 2a, 2b, 2c and 2d done in the test kernel** (`boot64/hello64.asm` boots into 64-bit long mode in QEMU). Stages 2 to 7 are next. The 32-bit XIE keeps working the whole time.

## Why do it (honest version)
- **Real PCs.** Almost every PC made in the last years has 64-bit UEFI firmware, and a 64-bit UEFI cannot start a 32-bit kernel. Real hardware (phase 12 of the roadmap) needs a 64-bit XIE.
- **Memory.** The 32-bit kernel sees 4 GB at most and XIE is tuned for 128 MB. 64-bit lets it use all the RAM.
- **Room.** `kernel.bin` is at 1,005,400 of 1,015,808 bytes. The limit comes from how the boot loader and the memory map are laid out, so part of this (Stage 0) can be fixed without going 64-bit at all.
- **Security.** A 64-bit address space makes address randomisation (ASLR / KASLR) meaningful, and SMEP / SMAP (the kernel cannot run or read user memory by mistake) are easier to add.
- **Plain C++ math.** 64-bit division and modulus work natively; the 32-bit kernel has no libgcc and has to avoid them.

What it does NOT do: it does not make XIE faster by itself and it adds no new feature you can see.

## The approach (decisions made up front)
1. **Only the kernel goes 64-bit first.** The ring 3 boxes (all 16 apps, the TLS box, the page renderer) stay 32-bit programs and run in the CPU's "compatibility mode" under the 64-bit kernel. That keeps the biggest, best-tested part of XIE untouched. Moving them to native 64-bit is a later, optional stage.
2. **BIOS boot first, UEFI later.** QEMU is the test machine, and it boots through BIOS. UEFI is its own stage at the end.
3. **The 32-bit XIE stays as the fallback.** Before Stage 1 the current source is tagged `xie32-final` (a git tag) and a copy of `os.img` is kept as `os32.img`. The 64-bit work happens next to it, not on top of it.
4. **Every stage ends with a test that must pass** and a screenshot. A stage is only delivered to you when its test passes, so you always have a working image.
5. **Small steps, one image per stage.** If something goes black, QEMU's debug log (`-d int,cpu_reset`) and a serial port log show where.

## Stages

### Stage 0: preparation, still 32-bit (DONE)
- Lift the `kernel.bin` size limit: DONE. It is now 1,900,544 bytes (the image ends where the programs start). A 1.7 MB test kernel booted fine.
- Make the code "pointer-clean": DONE. About 65 places that turned a pointer into a 32-bit number now use a pointer-sized type; the 32-bit build is byte-for-byte the same size.
- Compile-only 64-bit check (`g++ -m64 -fsyntax-only`): DONE, the pointer-cast errors are gone. Remaining 64-bit work (u32 fields that hold addresses, such as IDT and GDT entries) is Stage 2.
- List every piece of hand-written assembly and inline assembly (about 50 in `kernel.cpp`, 21 in `gfx.cpp`, the rest small).
- **Test:** the 32-bit image still passes every existing test.

### Stage 1: "hello" in 64-bit (DONE)
- `boot.asm` goes real mode -> protected mode -> long mode: page tables (identity map, 2 MB pages), turn on PAE, the long-mode bit and NX, load a 64-bit code segment.
- Prints "XIE 64 boot OK" on the screen and halts.
- **Test:** QEMU shows the message (`-cpu max`).

### Stage 2: the kernel core in 64-bit
- **2a DONE:** `boot64/` holds a tiny 64-bit C++ kernel that XIE's real, unchanged boot loader starts. It switches to long mode, maps 4 GB, draws on the 1440x900 screen and prints a 64-bit division result. Build with `bash boot64/build64.sh`, run with `boot64/run-k64.ps1`.
- **2b DONE:** 64-bit interrupt table, remapped PIC, 100 Hz timer, keyboard echo and a crash report screen (Esc triggers a test crash). Files: `boot64/k64_isr.asm`, `k64_main.cpp`.
- **Mouse, 2c and 2d DONE** (in `boot64/k64_main.cpp`): PS/2 mouse with an arrow, a free-list heap (`kmalloc`/`kfree`), a scrolling text console, and our own ATA disk driver. The disk driver reads sectors directly instead of through the BIOS, so the BIOS thunk is no longer needed for 64-bit mode.
- **Stage 2e DONE (December 20, 2026):** the real XIE kernel is built as a 64-bit program (`bash k64/build64k.sh` after `bash build.sh`; run `run64.ps1`). It boots to the log-on screen and desktop; Notepad, Settings and Files work; the Web page renderer runs in its sandbox box. How:
  - `k64/k64core.asm` replaces `kernel_entry.asm` and `kernel_sec.asm`: boot entry that switches to long mode, 64-bit interrupt/exception/system-call doors, `enter_user`/`leave_user`.
  - The doors build a small 32-bit-style register block, so all the C++ handlers and the 32-bit app boxes (which run in the CPU's compatibility mode) work unchanged.
  - `kernel.cpp` got `#ifdef __x86_64__` blocks: 16-byte IDT entries, 64-bit TSS, GDT with a 64-bit code segment, a PML4 page on top of the existing PAE tables, 64-bit control-register reads.
  - Disk access uses the native ATA driver; the BIOS disk helper is not used.
  - The old 32-bit build still works and is still the default `os.img`.
- Not yet tested in 64-bit: HTTPS (the TLS box and the e1000 network card), sound, all attack tests and fuzzers, USB boot. Next: Stage 3 testing sweep, Stage 5 security upgrades (SMEP/SMAP, KASLR), then UEFI.
- Compile the kernel with `-m64 -mno-red-zone -mgeneral-regs-only` (no floating-point registers in kernel code).
- New 64-bit GDT, IDT (16-byte gates), TSS and interrupt stubs; timer, keyboard, mouse, heap, console.
- Disk: keep the BIOS route first (a thunk that drops from 64-bit back to real mode and returns, like the existing `rm_thunk`), so any BIOS-bootable disk still works. A native AHCI / NVMe driver comes with the UEFI stage.
- **Test:** boots to the log-on screen at 1024x768.

### Stage 3: drivers and services
- ATA, FAT32, the e1000 network card (its DMA tables use 64-bit addresses), the SB16 sound card, the framebuffer, the file vault and the drive encryption.
- **Test:** open Files, DHCP + DNS, play a sound, mount the encrypted drive.

### Stage 4: ring 3 boxes under the 64-bit kernel
- Each box gets its own 4-level page tables; `int 0x80` and faults from compatibility mode; entry and exit with `iretq`; the watchdog and the saved-context fix from the TLS bug carry over.
- **Test:** all 16 apps, the TLS box, the page renderer (including a page with pictures), all attack keys, the firewall test, the fuzzers.

### Stage 5: security upgrades only 64-bit makes easy
- SMEP and SMAP, read-only kernel data after boot, KASLR, new stack canary.
- **Test:** the attack tests again, plus new ones for each feature.

### Stage 6: use the room
- All of the RAM, bigger boxes, remove the "no 64-bit division" workarounds, drop the old 32-bit paging code.

### Stage 7 (later, separate decision): native 64-bit apps and UEFI
- Build the apps as 64-bit programs; UEFI boot (graphics from the firmware, no BIOS calls), native disk and USB drivers. This is what real hardware needs.

## Risks
- **Black screens.** One wrong bit in the page tables or GDT and QEMU shows nothing. Mitigation: tiny steps, QEMU's `-d int,cpu_reset` log, a serial port log from Stage 1 on.
- **The BIOS disk thunk.** Going from 64-bit down to real mode and back is fiddly. Mitigation: it is a fallback path that can be replaced by loading everything before entering long mode.
- **Hidden 32-bit assumptions** in the code (pointer casts, `long` size, structure sizes shared with assembly). Mitigation: Stage 0 finds them while the 32-bit build still works.
- **Time.** Stages 0 and 1 are small. Stages 2 to 4 are the bulk and will take several sessions.

## Decisions for the owner
1. OK to start with Stage 0 (lifting the size limit and the pointer clean-up)? It helps even if the 64-bit move is later paused.
2. Boxes stay 32-bit at first (recommended), or go native 64-bit from the start (more work, more risk)?
3. UEFI and real hardware: after Stage 6, or not planned yet?
