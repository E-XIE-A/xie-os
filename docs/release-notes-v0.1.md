# XIE v0.1 - first version that starts on a real laptop

XIE is an operating system written from scratch in x86-64 assembly and C++. Every driver is written in-house.

## What is in this version

- Starts through UEFI from a USB stick, a SATA disk or an NVMe SSD (live mode: your profile and files stay on the stick).
- Dark, fixed look; log-on screen with one profile; 1440x900 desktop that also fits other screen sizes.
- Drivers written in-house: USB (xHCI with hubs, keyboard, mouse, flash drive), SATA (AHCI), NVMe, Intel HD Audio (set up), PS/2.
- Apps: Notepad, Code editor, Files, Pictures (BMP, JPEG, PNG), Paint, Photo Lab, Media Player, Video Editor, Beats, Web (TLS 1.3, no JavaScript), Assistant, Calculator, Clock, Calendar, To-Do, Unit Converter, PDF Reader, Terminal, Task Manager, Snake, Minesweeper, Settings, Help.
- Security: apps run in isolated ring 3 boxes, SMEP and SMAP, read-only kernel tables, NX, stack canary, Argon2id log-on passwords, whole-drive encryption, and a firewall with no listening ports.
- Installer (`install` in the Terminal): copies XIE from the stick to an internal disk, only after you confirm, and never to the disk it is running from.
- Works without a mouse: Alt + arrows move the pointer, Alt + Enter clicks, Ctrl + Alt + T opens the Terminal.

## How to try it

1. Build or download `xie-stick.img` and write it to a USB stick with Rufus (DD Image mode) or balenaEtcher. This erases the stick.
2. On a spare PC: turn Secure Boot off, boot from the stick in UEFI mode.
3. Log on, open the Terminal and type `hwinfo` to see what XIE found.

## Known limits

- Tested in QEMU and on one real laptop so far (Intel, UEFI). Expect rough edges on other hardware.
- Laptop touchpads that use I2C do not work yet; use a USB mouse or the keyboard shortcuts.
- No WiFi. No JavaScript in the Web app. Sound is not proven on real hardware.
- Secure Boot must be off (the loader is not signed).
- Do not use the `install` command on a computer whose disk you want to keep.
