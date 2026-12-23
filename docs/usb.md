# XIE on a real PC: the USB stick

XIE boots from a USB stick through UEFI and keeps everything on that stick: your profile and settings, and your files.
It has its own USB driver (xHCI, USB 3 controllers), so a USB keyboard, USB mouse and the stick itself work without any
driver from anybody else.

## What works and what does not (honest list)
- Works (tested in QEMU, USB only, no PS/2, no internal disk): UEFI boot, USB keyboard, USB mouse, the stick as system disk
  (profile, settings) and as data drive (Files), saving across restarts.
- NOT tested on real hardware yet. QEMU is kind; a real controller can behave differently. Use a spare PC first, never your main drive.
- USB hubs work (tested in QEMU with full-speed hubs, up to three in a row), and wireless receivers that are keyboard and mouse in one are handled
  (written to the standard, but QEMU has no such device to test with). Everything must be plugged in BEFORE XIE starts: it looks once, at start-up.
- Not there yet: laptop touchpads and keyboards that are not USB (I2C), WiFi (paused), UEFI Secure Boot (turn it off in the firmware setup).
- Type `hwinfo` in the Terminal: it prints what XIE found. Send me that text if something does not work.

## Make the stick
1. In `C:\XIE` run `.\make-stick.ps1` (needs Python). It makes `xie-stick.img` (1 GB; `-SizeMB 4096` for a bigger data area).
   Your profile comes from `disk.img` and your files from `xie-drive.vhd` if you have them.
2. Test it first in QEMU: `.\run-stick.ps1`.
3. Write it to a stick (this ERASES the stick): Rufus, choose the image, and when asked pick "DD Image mode"; or balenaEtcher.
4. On the spare PC: turn Secure Boot off, boot from the stick (F12 / F10 / Esc boot menu), pick the UEFI entry of the stick.
5. Plug in the keyboard and mouse. For the first try, straight into the PC is safest; a hub should work too. The first log-on screen should appear in a few seconds.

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
XIE system partition (type 0xDA); other disks are only listed. SSDs with 512-byte and 4096-byte sectors both work. One limit: a PC cannot START from a 4096-byte SSD with this image (the firmware counts the
partition table in big sectors), so start from the stick there.
Writing the image onto an internal NVMe SSD is done from another computer. Do NOT do this on a disk that has anything you want to keep.


## Sound (Intel HD Audio)
XIE plays sound through the HD Audio chip that almost every PC has (`gfx_hda.cpp`), or through a Sound Blaster 16 if there is one (QEMU).
Everything is converted to 44100 Hz stereo first, because many real chips refuse lower rates. HDMI sound and microphones are not supported.
`hwinfo` prints the chip, the codec number and how many outputs were opened.


## Installing XIE onto the PC's own disk
Start XIE from the stick (UEFI), open the Terminal and type `install`. It lists the internal SATA and NVMe disks:
- **empty** disks and disks that already hold XIE can be chosen;
- disks with anything else on them (Windows, Linux, files) are left alone. Only `install <n> --erase-other-data`, then typing ERASE
  and the disk number again, erases such a disk;
- the disk XIE runs from and SSDs with 4096-byte sectors are never offered.
The installer copies the stick's partitions, checks what it wrote, and writes the partition list last (a half-finished copy never
looks like a working XIE disk). Afterwards take the stick out and start the PC from that disk (Secure Boot off).

## Screens
The desktop is drawn at 1440x900. A bigger screen shows it in the middle; a smaller one (1366x768, 1280x800, 1024x768) gets it shrunk
to fit; screens with red-green-blue pixel order and screen memory above 4 GB are handled by the 64-bit kernel.

## Drive encryption on the stick and on installed disks
`driveenc on` now also works for the data partition on the USB stick and on an XIE SATA/NVMe disk. There the encrypted partition gets
type 0xDB (0xDA already marks the XIE system partition). Never switch off while it converts: a half-converted drive cannot be read.
