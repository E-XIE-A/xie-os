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
; 2) (the boot loader already put the 8 programs at 0x3E0000)
; 2b) install the real-mode thunk (BIOS disk access) at 0x7000
mov esi, rm_blob
mov edi, 0x7000
mov ecx, rm_blob_end - rm_blob
rep movsb
; 3) zero the BSS (a flat binary has no BSS in the file, so memory there holds whatever the loader left behind)
mov edi, 0x100000          ; (the linker puts .bss at 0x100000: see -Tbss in build.sh)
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

section .data
rm_blob:
incbin "rm_thunk.bin"
rm_blob_end:
