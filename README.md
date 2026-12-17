# XIE

A small operating system written from scratch in x86 assembly and C++, built by me.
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
- Pixel-graphics desktop (800x600, 32-bit colour) in a Windows 2000 style: desktop icons, taskbar with a dino Start button, Start menu, quick launch, clock, boot splash, log on screen, and a Shut Down dialog. Drawing uses Bochs VBE (BGA) with a linear framebuffer, the 8x16 font read from VGA font memory, and a back buffer. If pixel mode is not available it falls back to the text-mode desktop
- Window manager: draggable windows with gradient title bars, minimize and close buttons, and taskbar buttons
- Windowed apps: Calculator, System Info, Paint, and Minesweeper
- Text apps (Notes, Files, Terminal, Snake, Settings) run unchanged as real windows. Each one is a cooperative coroutine with its own stack and 80x25 screen buffer, so several can be open at once, and the title-bar X closes them cleanly
- Smooth rendering: graphics code built with -O2, SSE framebuffer copies when the CPU has them, and dirty-rectangle repainting so dragging a window only redraws the area that changed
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
| 0x10000  | Kernel (128 KB area)             |
| 0x30000  | Loadable programs (2 KB each)    |
| 0x400000 | Where a program runs             |
| 0x500000 | Heap start, up to 0x2000000      |
| 0xB8000  | VGA text screen (text fallback)  |
| 0x2100000| Pixel back buffer (800x600x4)    |

## Data disk layout

| Sector   | Use                                             |
|----------|-------------------------------------------------|
| 0        | File table (names, sizes)                       |
| 1        | Settings (theme, OS name, sound, pointer speed) |
| 2 and up | File data, 32 sectors (16 KB) per file          |

## Screenshots

![Log on](screenshots/win2k-logon.png)
![Desktop](screenshots/win2k-desktop.png)
![Start menu](screenshots/win2k-startmenu.png)
![Windows](screenshots/win2k-windows.png)
![Calculator](screenshots/win2k-calculator.png)
![System Info](screenshots/win2k-sysinfo.png)
![Terminal](screenshots/win2k-terminal.png)
![Shut Down](screenshots/win2k-shutdown.png)
![Several apps at once](screenshots/win2k-multi-apps.png)
![Notes and Terminal](screenshots/win2k-notes-terminal.png)

## Project files

- boot.asm: bootloader
- kernel_entry.asm: interrupt stubs and kernel entry
- kernel.cpp: the kernel and the text-mode apps
- gfx.cpp, gfx.h: pixel graphics library (BGA mode, font, primitives, cursor)
- gfx_shell.cpp: desktop, taskbar, and Start menu
- gfx_win.cpp, gapp_*.cpp: window manager and the Calculator, System Info, Paint, and Minesweeper apps
- gfx_dlg.cpp: boot splash, log on, and shut down dialogs
- gfx_text.cpp: draws a text app's screen into a pixel window
- gfx_task.cpp, gapp_textwin.cpp: coroutines and window glue that let the text apps run side by side
- gfx_assets1.cpp, gfx_assets2.cpp: icons and the dino logo
- api.h, prog_entry.asm, hello.cpp, countdown.cpp, guess.cpp: loadable programs
- build.sh: build script

## What I learned

Real-mode and protected-mode switching, BIOS disk services, interrupt handling,
memory allocation, hardware ports, and building a simple file system and GUI from nothing.
