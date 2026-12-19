[bits 32]
[extern program_main]

; first code of every program (it is linked at 0x400000, the start of the user window)
push dword 0                 ; the (unused) API* argument: the API is the int 0x80 door, not a pointer
call program_main
add esp, 4
mov eax, 0                   ; system call 0 = exit
xor ebx, ebx                 ; exit code 0
int 0x80
jmp $                        ; (never reached)
