[bits 32]
[extern kmain]
[extern __bss_start]
[extern _end]
[extern keyboard_handler]
[extern timer_handler]
[extern mouse_handler]
[global keyboard_stub]
[global timer_stub]
[global mouse_stub]

; ---- start-up (runs once, before kmain) ----
; 1) new stack in free memory (the boot loader's stack at 0x90000 sits inside this kernel's big BSS arrays)
mov esp, 0x3F0000
; 2) the loader put the 3 small programs at 0x40000, which is also where BSS arrays live. Copy them to a safe place first.
mov esi, 0x40000
mov edi, 0x3E0000
mov ecx, 6144 / 4
cld
rep movsd
; 3) zero the BSS (a flat binary has no BSS in the file, so memory there holds whatever the loader left behind)
mov edi, __bss_start
mov ecx, _end
sub ecx, edi
shr ecx, 2
xor eax, eax
rep stosd
call kmain
jmp $

keyboard_stub:
    pushad
    cld
    call keyboard_handler
    popad
    iretd

timer_stub:
    pushad
    cld
    push esp
    call timer_handler
    add esp, 4
    mov esp, eax
    popad
    iretd

mouse_stub:
    pushad
    cld
    call mouse_handler
    popad
    iretd