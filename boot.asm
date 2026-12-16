[org 0x7c00]

xor ax, ax
mov ds, ax
mov es, ax
mov ss, ax
mov sp, 0x7c00

mov [boot_drive], dl

mov ax, 0x0003
int 0x10

cld
mov si, msg_loading
call print_string

mov word [dap_segment], 0x1000
mov dword [dap_lba], 1
mov cx, 13

next_chunk:
    push cx
    mov si, dap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    pop cx
    jc disk_error
    add word [dap_segment], 0x400
    add dword [dap_lba], 32
    loop next_chunk

cli
lgdt [gdt_descriptor]
mov eax, cr0
or eax, 1
mov cr0, eax
jmp 0x08:protected_mode

disk_error:
    mov si, msg_error
    call print_string
    jmp $

print_string:
    lodsb
    cmp al, 0
    je .done
    mov ah, 0x0e
    int 0x10
    jmp print_string
.done:
    ret

boot_drive db 0
msg_loading db 'Loading kernel...', 0
msg_error db 'Disk read error!', 0

dap:
    db 0x10
    db 0
    dw 32
    dw 0
dap_segment:
    dw 0x1000
dap_lba:
    dd 1
    dd 0

gdt_start:
    dq 0x0000000000000000
    dq 0x00cf9a000000ffff
    dq 0x00cf92000000ffff
gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

[bits 32]
protected_mode:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, 0x90000
    jmp 0x10000

times 510-($-$$) db 0
dw 0xaa55