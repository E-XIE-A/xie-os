# XIE

A small operating system written from scratch in x86 assembly and C++, built by AE.
It boots in QEMU, runs in 32-bit protected mode, and has a desktop with a mouse,
a file system on a virtual disk, and several apps.

## Features

- Bootloader in assembly: loads the kernel from disk using BIOS LBA reads, sets up a GDT, and switches to 32-bit protected mode
- Interrupts: IDT, remapped PIC, 100 Hz timer, PS/2 keyboard and mouse drivers
- Memory manager: free-list heap allocator (kmalloc / kfree) with block merging, about 27 MB of heap
- Multitasking: timer-driven round-robin scheduler with context switching
- File system: 16 files of up to 16 KB each, saved to an ATA data disk with PIO reads and writes
- Programs: small separate programs loaded into memory at runtime through an API table
- PC speaker sound through the PIT
- Desktop with mouse pointer, hover, and click: Notes, Files, Calculator, Terminal, Snake, and Settings
- Text editor with arrow keys, Home, End, Delete, Page Up and Down, scrolling, and a status bar
- Files app: create, rename, copy, and delete with keyboard or mouse
- Settings: four color themes, custom OS name, sound, and pointer speed, saved to disk
- Terminal with command history, Tab completion, and commands such as ls, cp, mv, find, wc, edit, run, spawn, and mem
- Snake game with speed and color menu

## Build and run

Needs NASM, a 32-bit capable GCC, ld, and QEMU. On Windows, build inside WSL Ubuntu:

    sudo apt install build-essential nasm
    bash build.sh

Run with QEMU:

    qemu-system-x86_64 -m 64 -drive format=raw,file=os.img,if=ide,index=0 -drive format=raw,file=disk.img,if=ide,index=1 -audiodev dsound,id=snd0 -machine pcspk-audiodev=snd0

build.sh creates an empty disk.img the first time. Click inside the QEMU window to
capture the mouse, and press Ctrl+Alt+G to release it.

## Memory map

| Address  | Use                              |
|----------|----------------------------------|
| 0x07C00  | Boot sector                      |
| 0x10000  | Kernel (64 KB area)              |
| 0x20000  | Loadable programs (2 KB each)    |
| 0x400000 | Where a program runs             |
| 0x500000 | Heap start, up to 0x2000000      |
| 0xB8000  | VGA text screen                  |

## Data disk layout

| Sector   | Use                                             |
|----------|-------------------------------------------------|
| 0        | File table (names, sizes)                       |
| 1        | Settings (theme, OS name, sound, pointer speed) |
| 2 and up | File data, 32 sectors (16 KB) per file          |

## Screenshots

![Boot](screenshots/boot.png)
![Desktop](screenshots/desktop-dino.png)
![Start menu](screenshots/start-menu-dino.png)
![Dino Start button](screenshots/dino-start-button.png)
![Windows](screenshots/windows-dino.png)
![Calculator](screenshots/calculator-window.png)
![Files](screenshots/files.png)
![Editor](screenshots/editor.png)
![Settings](screenshots/settings-teal.png)
![Terminal](screenshots/terminal.png)
![Snake](screenshots/snake.png)

## Project files

- boot.asm: bootloader
- kernel_entry.asm: interrupt stubs and kernel entry
- kernel.cpp: the kernel and all apps
- api.h, prog_entry.asm, hello.cpp, countdown.cpp, guess.cpp: loadable programs
- build.sh: build script

## What I learned

Real-mode and protected-mode switching, BIOS disk services, interrupt handling,
memory allocation, hardware ports, and building a simple file system and GUI from nothing.