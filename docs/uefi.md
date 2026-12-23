# Booting XIE through UEFI

Most PCs made after about 2012 start through UEFI, not the old BIOS. `uefi/xie_efi.c` is a small UEFI program
(`BOOTX64.EFI`, about 7 KB) that does what the BIOS boot loader does:

1. reads `\XIE\kernel64.bin`, `\XIE\programs.bin` and `\XIE\font.bin` from the FAT drive it started from,
2. picks a graphics mode of at least 1440x900 (32-bit, blue-green-red pixels; the exact 1440x900 mode if there is one),
3. leaves the firmware and runs a trampoline that copies the kernel to 0x210000, the programs to 0x3E0000 and the font
   to 0x6000, writes the screen record at 0x5F00 (the same one the BIOS loader writes), drops from 64-bit to 32-bit
   mode and jumps to the kernel. From there XIE boots exactly like the BIOS image (`os64.img`).

Just before step 3 the loader also draws a plain start-up picture (black with a grey XIE). To see the loader's text
   instead (useful when something does not start), put a small file `XIE\verbose.txt` on the stick (any content, for example the
   letter 1). The loader also prints where the screen memory is; many new laptops put it above 4 GB, which the kernel handles.

Build: `bash build.sh && bash k64/build64k.sh && bash uefi/build_uefi.sh` makes the `esp/` folder.

Test in QEMU (Windows): `powershell -ExecutionPolicy Bypass -File .\run-uefi.ps1`.

Real PC: format a USB stick as FAT32, copy the *contents* of `esp/` (the `EFI` and `XIE` folders) to its root, turn
Secure Boot off in the PC's setup (XIE is not signed yet) and choose the stick in the boot menu.

## What works and what does not (honest)
- Tested in QEMU with UEFI firmware (OVMF): log-on, desktop, Terminal, apps, network card.
- On a real PC today you will see the XIE desktop at best, but: XIE only has an IDE/ATA disk driver (modern PCs use
  SATA-AHCI or NVMe, so XIE finds no disk and the log-on profiles can not load), and only PS/2 keyboard and mouse
  drivers (laptop keyboards and touchpads are often USB or I2C inside). Those drivers (AHCI/NVMe, xHCI + USB HID)
  are the next steps for real hardware. Do not try it on your main laptop's drive: the loader only reads the USB stick.
- Needs a graphics mode with blue-green-red pixels and a framebuffer below 4 GB; if the firmware has none the loader
  stops with a message.
- The loader uses no firmware services after start-up, so there is no UEFI runtime clock/reset support yet.

## USB keyboard, mouse and stick
Real PCs need USB input and a disk XIE can read. See docs/usb.md (`make-stick.ps1`, `run-stick.ps1`, the `hwinfo` command).
