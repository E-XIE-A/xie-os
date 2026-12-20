[bits 32]
[extern kmain]
[extern keyboard_handler]
[extern timer_handler]
[extern mouse_handler]
[global keyboard_stub]
[global timer_stub]
[global mouse_stub]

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