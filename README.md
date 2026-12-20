# XIE: a hobby operating system

XIE is an operating system written from scratch in **x86 assembly and C++**. It boots in the QEMU emulator into a **1440x900 Windows Vista / Aero-style desktop** with a log-on screen, a Start menu, resizable windows and a set of everyday apps. The long-term goal is a secure, daily-usable OS where every driver is written in-house.

## Features

- Own boot loader, kernel, window manager and drivers (no libraries, no host OS underneath)
- 1440x900, 32-bit colour (VBE), translucent "glass" windows, dirty-rectangle redrawing
- **Resizable and maximisable windows** (drag the bottom-right corner, or use the maximise button), **Alt+Tab** to switch windows
- **Shared clipboard** between apps (Ctrl+C / X / V), text selection in Notepad
- **Apps run in isolated ring 3 boxes**, each in its own address space; they draw through a command list that the kernel clips, and talk to the kernel only through system calls
- Vista-style **log-on screen** with profiles; passwords hashed with Argon2id, with a lockout
- **FAT32 data drive** (the format Windows reads), with a **Files** app: copy, cut, paste, rename, drag and drop, and a **Trash** (deleted files go to /Trash until you empty it)
- **Web** app with its own HTML engine and **TLS 1.3 client** (certificate and site name always checked); files the browser cannot show are saved to /Downloads
- **Settings**: personalise, date and time, **time zone** (with US summer time), sound and mouse
- Media Player (WAV music, `.xvd` video), Pictures (BMP and JPEG viewer, from-scratch decoder), Paint, Notepad, Code editor, Calculator, Clock, Terminal, Task Manager, Snake, Minesweeper and more
- Settings are saved to the data drive (`/System/settings.txt`)
- Kernel hardening: stack canary, always-on paging, read-only kernel code, unmapped NULL page, NX (PAE paging)

## Quick start

You need: Windows with **WSL** (Ubuntu) for building, **QEMU** for running, and **Python 3**.

1. Install the tools in WSL: `sudo apt install nasm g++ binutils python3`
2. Build (in WSL):
   ```
   cd /mnt/c/XIE
   bash build.sh
   ```
   This makes `os.img`.
3. Make the data drive (first time, or when you change media): `python tools/pack_media.py`
   (needs `ffmpeg` only if you add MP3/MP4 files; see [docs/drive.md](docs/drive.md))
4. Run in PowerShell: `powershell -ExecutionPolicy Bypass -File .\run.ps1`

Always shut down from the Start menu so the data drive is written properly.

## Documentation

| File | What's in it |
|---|---|
| [docs/apps.md](docs/apps.md) | Every app and its keyboard shortcuts |
| [docs/drive.md](docs/drive.md) | The FAT32 data drive, adding files, supported formats |
| [docs/drive-encryption.md](docs/drive-encryption.md) | `passwd` and whole-drive encryption |
| [docs/architecture.md](docs/architecture.md) | Boot flow, memory map, window manager |
| [docs/security.md](docs/security.md) | The honest list of what is and is not protected |
| [docs/64bit-plan.md](docs/64bit-plan.md) | The staged plan for moving to 64-bit |
| [docs/usb-boot.md](docs/usb-boot.md) | Booting from a USB stick (experimental) |

## Screenshots

![The XIE desktop](docs/screenshots/xie-desktop.png)

![Log-on screen](docs/screenshots/xie-logon.png)

![Terminal: security status and drive encryption](docs/screenshots/xie-security-terminal.png)

## Known limitations

- **Runs in QEMU only so far.** Real hardware needs UEFI boot, AHCI/NVMe, USB and sound drivers (all planned, all to be written in-house).
- **32-bit today.** A 64-bit move is planned in stages (see `docs/64bit-plan.md`).
- **No WiFi.** Networking work is on hold.
- **No JavaScript** in the Web app, so many modern sites will not work.
- Needs legacy BIOS / CSM boot, not UEFI.
- Audio needs a Sound Blaster 16 (QEMU `-device sb16`).
- Kernel image limited to 1,900,544 bytes; QEMU runs with 128 MB of RAM.

## Credits

Built by the XIE author. Source: github.com/E-XIE-A/xie-os
