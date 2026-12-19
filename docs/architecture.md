# How XIE works

## Boot flow

1. **BIOS** loads `boot.asm` (the 512-byte boot sector), which in real mode:
   - saves the BIOS 8x16 text font at **0x6000**,
   - searches for a **1024x768, 32-bit** VBE mode, sets it, and stores the framebuffer address/pitch at **0x5F00** (marker `'VXE!'` means a mode was set),
   - loads the kernel and jumps to **0x10000**.
2. `kernel_entry.asm` sets the stack to **0x3F0000**, copies the three small demo programs (staged by the loader at **0x70000**, possibly inside the kernel BSS) to **0x3E0000**, and installs the **real-mode BIOS thunk** (`rm_thunk.asm`) at **0x7000**.
3. `kernel.cpp` starts: heap, keyboard, mouse, ATA disk, shell; the graphics desktop (`gfx*.cpp`) takes over, shows the log-on screen, then the desktop.

`build.sh` links the kernel at 0x10000. **kernel.bin must be <= 393,216 bytes** (it is padded to exactly that), and kernel image plus BSS must end below 0x9C000 (VGA memory starts at 0xA0000). Graphics code (`gfx*.cpp`, `gapp*.cpp`) is compiled with `-O2`; `kernel.cpp` with `-O0`. The three demo programs (`hello`, `countdown`, `guess`) are each limited to 2048 bytes and linked at 0x400000.

`os.img` = boot sector + kernel + programs (410,112 bytes). `disk.img` (1 MB) is created if missing.

## Data drive access (`gfx_blk.cpp`)

Chosen at start-up, two ways:
1. **BIOS:** if the disk XIE booted from (USB stick or hard disk) has a FAT32 partition, the kernel calls BIOS **int 13h** through the real-mode thunk at **0x7000** (`rm_thunk.asm`). The thunk drops to real mode, makes the call, and returns.
2. **IDE (ATA) PIO** on the secondary channel, master drive (ports 0x170-0x177): the extra QEMU drive `xie-drive.vhd`.

There is no USB driver; the BIOS does the USB work.

## Memory map (64 MB RAM)

| Address | Use |
|---|---|
| 0x5F00 | VBE info (framebuffer, pitch) |
| 0x6000 | BIOS font |
| 0x7000 | real-mode thunk |
| 0x10000 | kernel (up to 0x9C000 incl. BSS) |
| 0x70000 | programs staged by the loader |
| 0x200000 | audio DMA ring (64 KB) |
| 0x3E0000 | demo programs (copied) |
| 0x3F0000 | stack (grows down) |
| 0x500000 – 0x2000000 | heap |
| 0x2100000 | back buffer |
| 0x2500000 | wallpaper (3 MB) |
| 0x2880000 | Paint canvas |
| 0x2990000 | compressed video frame |
| 0x2A00000 | video frame |
| 0x2B00000 | video preview |
| 0x2C00000 | picture pixels (12 MB) |
| 0x3900000 | picture file (up to 4 MB) |

## Window manager (`gfx_win.cpp`)

Everything draws into the **back buffer**, then only changed parts are copied to the screen. The window manager records **dirty rectangles** (overlapping or nearby ones are merged, clamped to the screen); the shell loops `gwin_take_damage()` and repaints just those areas.

Each app is a `GApp` struct of function pointers (`gfx_win.h`): `title`, `icon16`, client size `cw/ch`, and callbacks `init`, `draw`, `click`, `move`, `release`, `key`, `tick` (once a second), `close`. A window is a `GWin` with position, size and 16 scratch ints. Apps are registered in the `GA_*` enum (17 apps). There are no separate processes: the window manager calls the callbacks.

## Building and running

- Build in WSL: `cd /mnt/c/XIE; bash build.sh` (needs `nasm`, `g++`, `ld`).
- Run in PowerShell: `.\run.ps1` or `.\run-usb.ps1` (`run.ps1` was missing from the folder this was written from).
- Tools: `tools/pack_media.py`, `tools/xiedrive.py`, `tools/mkimage.py`.
