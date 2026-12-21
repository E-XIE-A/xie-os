# XIE on a real PC: the USB stick

XIE boots from a USB stick through UEFI and keeps everything on that stick: your profile and settings, and your files.
It has its own USB driver (xHCI, USB 3 controllers), so a USB keyboard, USB mouse and the stick itself work without any
driver from anybody else.

## What works and what does not (honest list)
- Works (tested in QEMU, USB only, no PS/2, no internal disk): UEFI boot, USB keyboard, USB mouse, the stick as system disk
  (profile, settings) and as data drive (Files), saving across restarts.
- NOT tested on real hardware yet. QEMU is kind; a real controller can behave differently. Use a spare PC first, never your main drive.
- Not there yet: laptop touchpads and keyboards that are not USB (I2C), USB hubs (plug the keyboard and mouse straight into the PC),
  internal SATA/NVMe disks (a later step), WiFi (paused), UEFI Secure Boot (turn it off in the firmware setup).
- Type `hwinfo` in the Terminal: it prints what XIE found. Send me that text if something does not work.

## Make the stick
1. In `C:\XIE` run `.\make-stick.ps1` (needs Python). It makes `xie-stick.img` (1 GB; `-SizeMB 4096` for a bigger data area).
   Your profile comes from `disk.img` and your files from `xie-drive.vhd` if you have them.
2. Test it first in QEMU: `.\run-stick.ps1`.
3. Write it to a stick (this ERASES the stick): Rufus, choose the image, and when asked pick "DD Image mode"; or balenaEtcher.
4. On the spare PC: turn Secure Boot off, boot from the stick (F12 / F10 / Esc boot menu), pick the UEFI entry of the stick.
5. Plug the keyboard and mouse straight into the PC (no hub). The first log-on screen should appear in a few seconds.

## Layout of the stick (MBR)
1. EFI system partition (FAT32, 48 MB): `EFI\BOOT\BOOTX64.EFI`, `XIE\kernel64.bin`, `programs.bin`, `font.bin`
2. XIE system area (type 0xDA, 8 MB): profiles, settings
3. Data partition (FAT32): what Files shows. You can also read it on Windows (it is plain FAT32).

## If the screen stays black or there is no mouse
Run `hwinfo` if you can reach a Terminal and tell me the text. A black screen before the log-on is the loader or the graphics mode:
tell me the PC's make and model.

## Internal SATA disks (AHCI)
XIE also has a SATA driver. If you write `xie-stick.img` onto an internal SATA disk or SSD (from another computer, or put a second disk
in a spare PC) and boot from it, XIE uses that disk the same way as the stick. Safety rule: XIE only ever writes to a SATA disk that
already holds an XIE system partition (type 0xDA). Every other disk is only listed by `hwinfo` ("left alone"). 

## NVMe SSDs
XIE has an NVMe driver as well (the SSDs in most modern laptops), with the same safety rule: it only writes to an NVMe disk that already holds an
XIE system partition (type 0xDA); other disks are only listed. Only SSDs with 512-byte sectors work for now (most do; some report 4096).
Writing the image onto an internal NVMe SSD is done from another computer. Do NOT do this on a disk that has anything you want to keep.
