; Start of a ring 3 app. The kernel jumps here once per event; this is the first object in the link, so this is address UA_BASE.
[bits 32]
section .text
global _start
extern ua_main
_start:
    cld
    call ua_main
    xor eax, eax                 ; system call 0 = exit(0)
    xor ebx, ebx
    int 0x80
.hang:
    jmp .hang
