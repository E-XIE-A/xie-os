# How XIE boots (two-stage loader, kernel above 1 MB)

1. The BIOS loads sector 0 (`boot.asm`, stage 1, 512 bytes) to 0x7C00. It only reads stage 2 (sectors 1-8) to 0x7E00.
2. Stage 2 turns on the A20 line, then reads the kernel in 16 KB pieces to a buffer at 0x10000. After each piece it enters protected mode for a moment to give the ES segment a 4 GB limit, returns to real mode ("unreal mode"), and copies the piece to **0x210000 and up**. The 8 user programs go to 0x3E0000.
3. Stage 2 asks the BIOS for the font and the 1024x768 screen, switches to 32-bit protected mode and jumps to 0x210000 (`kernel_entry.asm`).
4. The kernel zeroes its BSS (0x100000), builds the GDT/IDT/page tables, and turns paging on.

Memory map: BSS 0x100000-0x1F0000, audio 0x200000, kernel 0x210000-0x3D0000 (limit about 1 MB), programs 0x3E0000, stack 0x3F0000, page tables 0x3F8000-0x3FD000, user window 0x400000, heap 0x500000-0x2000000.
`build.sh` computes how many pieces the kernel needs and passes it to the assembler.
