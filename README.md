# XIE: a hobby operating system

XIE is an operating system written from scratch in **x86-64 assembly and C++**. It starts through **UEFI** from a USB stick, a SATA disk or an NVMe SSD, and shows a dark, locked-down **1440x900 desktop** with a log-on screen, windows and a set of everyday apps. The long-term goal is a secure, daily-usable OS where every driver is written in-house.

![The XIE desktop](docs/screenshots/xie-desktop.png)

## Features

- Own UEFI loader, 64-bit kernel, window manager and drivers (no libraries, no host OS underneath)
- **Boots from a USB stick** (live: your profile and files stay on the stick), and can **install itself** onto an internal SATA or NVMe disk (it only erases a disk after you confirm, and never the disk it is running from)
- **Homemade drivers**: USB (xHCI with hubs, keyboard, mouse, flash drive), SATA (AHCI), NVMe, Intel HD Audio, PS/2, a network card; an ACPI scan lists what a laptop has (`hwinfo`)
- **Works with other screen sizes**: the desktop is drawn at 1440x900 and shrunk or centred to fit, with either pixel order, and screen memory above 4 GB
- **Apps run in isolated ring 3 boxes**, each in its own address space; they talk to the kernel only through system calls
- Kernel hardening: stack canary, read-only kernel code and tables, NX, **SMEP and SMAP**, unmapped NULL page; log-on passwords hashed with Argon2id, with a lockout
- **Whole-drive encryption** for the data drive (`driveenc on`) and encrypted files (`lock` / `unlock`)
- One computer, one profile, one fixed dark look
- **FAT32 data drive** (the format Windows reads) with a **Files** app: copy, cut, paste, rename, drag and drop, and a Trash
- **Web** app with its own HTML engine and **TLS 1.3 client** (certificate and site name always checked); no JavaScript
- Apps: Notepad, Code editor, Calculator, Clock, **Calendar**, **To-Do**, **Unit Converter**, **PDF Reader**, Pictures (BMP, JPEG, PNG), Paint, Photo Lab, Media Player (WAV music, `.xvd` video), Video Editor, Beats, Assistant, Terminal, Task Manager, Snake, Minesweeper, Settings, Help
- **Print Screen** saves `/Pictures/Screenshot-NNN.bmp`

![Log-on screen](docs/screenshots/xie-logon.png)

![The app menu](docs/screenshots/xie-menu.png)

## Quick start

You need: Windows with **WSL** (Ubuntu) for building, **QEMU** for running, and **Python 3**.

1. Install the tools in WSL: `sudo apt install nasm g++ clang lld binutils python3`
2. Build (in WSL):
   ```
   cd /mnt/c/XIE
   bash build.sh
   bash k64/build64k.sh
   bash uefi/build_uefi.sh
   ```
   This makes the 64-bit kernel and the `esp/` folder (the files for a UEFI boot).
3. Run in QEMU, in PowerShell: `powershell -ExecutionPolicy Bypass -File .\run-uefi.ps1`
4. Make a USB stick image: `.\make-stick.ps1` (needs Python). It writes `xie-stick.img`; write that to a stick with Rufus (DD Image mode) or balenaEtcher. This erases the stick.
5. Boot a PC from the stick: UEFI mode, **Secure Boot off** (XIE is not signed), pick the stick in the boot menu.

Always shut down from the XIE menu so the data drive is written properly.

## Documentation

| File | What's in it |
|---|---|
| [docs/apps.md](docs/apps.md) | Every app and its keyboard shortcuts |
| [docs/uefi.md](docs/uefi.md) | How the UEFI loader starts the kernel |
| [docs/usb-boot.md](docs/usb-boot.md) | Booting from a USB stick |
| [docs/usb.md](docs/usb.md) | The USB drivers |
| [docs/drive.md](docs/drive.md) | The FAT32 data drive, adding files, supported formats |
| [docs/drive-encryption.md](docs/drive-encryption.md) | `passwd` and whole-drive encryption |
| [docs/architecture.md](docs/architecture.md) | Boot flow, memory map, window manager |
| [docs/security.md](docs/security.md) | The honest list of what is and is not protected |

## Security status

![Terminal: security status](docs/screenshots/xie-security-terminal.png)

## Known limitations

- **Mostly tested in QEMU.** First starts on real laptops are under way; expect rough edges with firmware, USB controllers and graphics modes.
- **Laptop touchpads** that use I2C do not work yet (a USB mouse does). No WiFi; networking work is on hold.
- **No JavaScript** in the Web app, so many modern sites will not work.
- Sound is only set up (Intel HD Audio); it has not been heard on real hardware yet.
- Secure Boot must be off (the loader is not signed).
- Kernel image limited to 1,900,544 bytes.

## Credits

Built by the XIE author. Source: github.com/E-XIE-A/xie-os
