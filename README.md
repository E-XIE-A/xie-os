# XIE — a hobby operating system

<p align="center"><img src="screenshots/xie-desktop.png" alt="The XIE desktop" width="860"></p>

<p align="center"><em>The XIE desktop, running in QEMU. Every pixel here is drawn by XIE itself.</em></p>

XIE is a small operating system written from scratch in **x86 assembly and C++**. It boots on a PC (or in the QEMU emulator) into a **1024x768 Windows Vista / Aero-style desktop** with a log-on screen, a Start menu, draggable windows, and a handful of apps: files, text editor, pictures, music and video player, paint, games and more.

> XIE is a learning project, not a production system.

<p align="center">
<img src="screenshots/xie-logon.png" alt="Log-on screen" width="420"> <img src="screenshots/xie-start-menu.png" alt="Start menu" width="420"><br>
<img src="screenshots/xie-media-player.png" alt="Media Player" width="420"> <img src="screenshots/xie-web-browser.png" alt="Web browser" width="420">
</p>

> **Older versions** of this README described an 800x600 "Windows 2000" look. That is gone. XIE is now 1024x768 and Vista-styled.

## Features

- Own boot loader, kernel, window manager, and drivers (no libraries, no host OS underneath)
- 1024x768, 32-bit colour (VBE graphics), translucent "glass" window style, smooth dirty-rectangle redrawing
- Vista-style **log-on screen** with several profiles and optional passwords
- Start menu, taskbar, desktop icons, draggable windows, minimize / close
- **FAT32 data drive** (the same format Windows reads), with a **Files** app: copy, cut, paste, rename, delete, drag and drop
- **Media Player**: WAV music and `.xvd` video (made from MP3/MP4 etc. by a helper script), Sound Blaster 16 sound
- **Pictures**: BMP and baseline JPEG viewer (from-scratch JPEG decoder), set wallpaper
- Notepad, Calculator, Clock/Calendar, Paint, Snake, Minesweeper, Terminal, Task Manager, Settings, Help, System Info
- Settings are saved to the data drive (`/System/settings.txt`)
- Experimental: boots from a **BIOS USB stick** (see [docs/usb-boot.md](docs/usb-boot.md))

## Quick start

You need: Windows with **WSL** (Ubuntu) for building, **QEMU** for running, and **Python 3**.

1. Install the tools in WSL: `sudo apt install nasm g++ binutils python3`
2. Build (in WSL):
   ```
   cd /mnt/c/XIE
   bash build.sh
   ```
   This makes `os.img` (boot sector + kernel + 3 tiny demo programs).
3. Make the data drive (first time, or when you change media): `python tools/pack_media.py`  
   (needs `ffmpeg` only if you add MP3/MP4 etc.; see [docs/drive.md](docs/drive.md))
4. Run in PowerShell:
   - `.\run.ps1` — normal QEMU run (OS disk + data drive + sound card)
   - `.\run-usb.ps1` — run from the single-disk USB-style image `xie-usb.img`

**Heads-up:** `run.ps1` was not present in the copy of the folder this documentation was written from; only `run-usb.ps1` was. If you don't have `run.ps1`, the in-OS Help says QEMU needs the data drive as the third IDE drive: `-drive format=raw,file=xie-drive.vhd,if=ide,index=2`, plus `-m 64` and `-device sb16,audiodev=snd0` for sound. Check `run-usb.ps1` for a working example of the audio flags.

Always shut down from the Start menu so the data drive is written properly.

## Documentation

| File | What's in it |
|---|---|
| [docs/apps.md](docs/apps.md) | Every app and its keyboard shortcuts |
| [docs/drive.md](docs/drive.md) | The FAT32 data drive, adding files, supported formats |
| [docs/usb-boot.md](docs/usb-boot.md) | Booting from a USB stick (**experimental**) |
| [docs/architecture.md](docs/architecture.md) | Boot flow, memory map, window manager |
| [docs/media-player.md](docs/media-player.md) | Media Player details (some parts are from an older version; see note inside) |

## Screenshots

Screenshots go in [`docs/screenshots/`](docs/screenshots/) (for example `vista-desktop.png`, `vista-logon.png`, `vista-startmenu.png`, `vista-windows.png`). Some older screenshots exist in the project's `shots/` folder. This README doesn't embed images itself; add them with `![desktop](docs/screenshots/vista-desktop.png)` once you copy them in.

## Known limitations

- **No networking** at all.
- **No USB drivers.** On real hardware the keyboard and mouse only work if the BIOS emulates PS/2 for USB devices; storage is reached through BIOS calls.
- **USB boot is experimental and untested on real hardware.** It has only been run in QEMU.
- **No PNG** and **no progressive JPEG** (baseline JPEG and BMP only).
- **No real multitasking:** apps are windows that the window manager redraws and ticks (once a second); there are no separate processes for them.
- Needs **legacy BIOS / CSM** boot, not UEFI.
- Audio needs a Sound Blaster 16 (QEMU `-device sb16`).
- Fixed 64 MB RAM layout; kernel image limited to 393,216 bytes.
- The old text-mode apps (Notes, Terminal, Snake...) still exist inside windows.

## Credits

Built by E-XIE-A. Source link in the in-OS About topic: github.com/E-XIE-A/xie-os.


## Security and boot update
* Two-stage boot loader that loads the kernel above 1 MB (`docs/boot.md`): room to grow to about 1 MB.
* Log-on passwords are Argon2id with salts and a lockout; profiles also live on the data drive so USB-only boots keep them.
* Kernel hardening: stack canary, always-on paging, read-only kernel code, unmapped NULL page.
* Terminal commands `lock <path>` / `unlock <path>` encrypt and decrypt files with a password.
* The Web app can load plain `http://` pages over the network card; `https://` is refused until TLS exists.
* Read `docs/security.md` for the honest list of what is and is not protected.
