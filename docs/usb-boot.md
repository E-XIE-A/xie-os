# Booting XIE from a USB stick

> **EXPERIMENTAL — untested on real hardware.** XIE has only been run in QEMU. Booting from a real USB stick is a work in progress and may fail, show a black screen, or have no keyboard/mouse. Use a stick with nothing important on it.

## 1. Build the image

Build the OS and the data drive first (see the [README](../README.md)), then in the XIE folder:

```
python tools/mkimage.py
```

This takes `os.img` and `xie-drive.vhd` and writes **`xie-usb.img`**: one disk image where sector 0 is the XIE boot sector plus partition table, the kernel follows, and the FAT32 data partition starts at sector 2048. Options: `--os`, `--drive`, `--out`.

Test it in QEMU first: `.\run-usb.ps1`.

## 2. Write it to a stick (this ERASES the stick)

- **Rufus:** pick the stick, choose `xie-usb.img`, and when asked pick **"DD Image" mode**.
- **balenaEtcher:** Flash from file -> `xie-usb.img`.
- **Linux/WSL `dd`:** `sudo dd if=xie-usb.img of=/dev/sdX bs=4M status=progress` (double-check `sdX`!).

## 3. Boot it

- The PC must boot in **legacy BIOS / CSM** mode. Pure UEFI will not work. Turn off Secure Boot and enable CSM/Legacy in firmware setup, then pick the USB stick in the boot menu.
- XIE has **no USB driver**. The keyboard and mouse only work if the BIOS offers **PS/2 / USB-legacy emulation** for them. If you have no keyboard or mouse in XIE, look for such a setting.
- The disk is accessed through BIOS int 13h calls, so the BIOS has to expose the stick as a bootable hard disk.

## Profiles do not persist on USB-only boot (for now)

Log-on profiles are stored in the last sector (2047) of **`disk.img`**, the first data disk used in the QEMU setup (see `gfx_logon.cpp`). When you boot only from the USB stick there is no `disk.img`, so profiles you create may not be saved. Settings and files on the FAT32 partition (`/System/settings.txt`, Documents...) live on the data drive and are a separate matter. A proper fix is future work.
