; Start of the page renderer (ring 3). The kernel jumps here once per command; the first object in the link, so this is address SB_BASE.
[bits 32]
section .text
global _start
extern sbx_main
_start:
    cld
    call sbx_main
    xor eax, eax                 ; system call 0 = exit(0)
    xor ebx, ebx
    int 0x80
.hang:
    jmp .hang
