; XIE real-mode thunk: lets the 32-bit kernel call the BIOS disk service (int 13h) and come back.
; This file is assembled to rm_thunk.bin, linked into the kernel image and copied to 0x7000 at start-up.
; The kernel calls it like a function:  call 0x7000.   The request is in low memory:
;   0x5F20  disk address packet (16 bytes)      0x5F30  BIOS function (0x42 read, 0x43 write)
;   0x5F34  BIOS drive number (0x80 = first disk)   0x5F38  result: AH from the BIOS      0x5F3C  1 if the carry flag was set
; The data itself goes through the "bounce buffer" at 0x1000 (the packet points there).
[org 0x7000]
; NX: this page (0x7000) is mapped read-only + executable. Everything this code WRITES lives in the request page (not executable):
idt_save equ 0x5F50      ; 6 bytes
gdt_save equ 0x5F58      ; 6 bytes
esp_save equ 0x5F60
cr0_save equ 0x5F64
cr4_save equ 0x5F68
mask1    equ 0x5F6C
mask2    equ 0x5F6D
[bits 32]
entry32:
    pushad
    pushfd
    cli
    mov [esp_save], esp
    sidt [idt_save]
    sgdt [gdt_save]              ; remember the KERNEL's GDT (it has the user segments and the TSS) so we can put it back
    mov eax, cr0
    mov [cr0_save], eax          ; remember the paging state: real mode needs paging OFF
    and eax, 0x7FFFFFFF
    mov cr0, eax                 ; (the kernel identity-maps memory, so this code keeps running)
    mov eax, cr4
    mov [cr4_save], eax          ; PAE paging (NX) is a CR4 setting: remember it, switch it off while we are in real mode
    and eax, 0xFFFFFFDF
    mov cr4, eax
    in al, 0x21
    mov [mask1], al
    in al, 0xA1
    mov [mask2], al
    lgdt [gdtr]
    jmp 0x18:pm16

[bits 16]
pm16:
    mov ax, 0x20                 ; 16-bit data segments (limit 64K) before leaving protected mode
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov eax, cr0
    and eax, 0xFFFFFFFE
    mov cr0, eax
    jmp 0x0000:real

real:
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7BF0
    lidt [ridt]
    ; give the interrupt controller the numbers the BIOS expects (IRQ0-7 = 08h-0Fh, IRQ8-15 = 70h-77h); only the timer stays on
    mov al, 0x11
    out 0x20, al
    out 0xA0, al
    mov al, 0x08
    out 0x21, al
    mov al, 0x70
    out 0xA1, al
    mov al, 0x04
    out 0x21, al
    mov al, 0x02
    out 0xA1, al
    mov al, 0x01
    out 0x21, al
    out 0xA1, al
    mov al, 0xFE
    out 0x21, al
    mov al, 0xFF
    out 0xA1, al
    sti
    mov ah, [0x5F30]
    mov al, 0
    mov dl, [0x5F34]
    mov si, 0x5F20
    mov byte [0x5F3C], 0
    int 0x13
    jnc .ok
    mov byte [0x5F3C], 1
.ok:
    mov [0x5F38], ah
    cli
    ; put the interrupt controller back the way the kernel had it (IRQ0-7 = 20h-27h, IRQ8-15 = 28h-2Fh)
    mov al, 0x11
    out 0x20, al
    out 0xA0, al
    mov al, 0x20
    out 0x21, al
    mov al, 0x28
    out 0xA1, al
    mov al, 0x04
    out 0x21, al
    mov al, 0x02
    out 0xA1, al
    mov al, 0x01
    out 0x21, al
    out 0xA1, al
    mov al, [mask1]
    out 0x21, al
    mov al, [mask2]
    out 0xA1, al
    lgdt [gdtr]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp dword 0x08:pm32

[bits 32]
pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    lidt [idt_save]
    lgdt [gdt_save]              ; the kernel's own GDT again (not our tiny 5-entry one)
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov eax, [cr4_save]
    mov cr4, eax                 ; PAE bit back first (it must be set before paging is switched on)
    mov eax, [cr0_save]
    mov cr0, eax                 ; paging back on if the kernel had it on (CR3 was never touched)
    mov esp, [esp_save]
    popfd
    popad
    ret

align 8
gdt:
    dq 0
    dq 0x00CF9A000000FFFF        ; 0x08 32-bit code
    dq 0x00CF92000000FFFF        ; 0x10 32-bit data
    dq 0x00009A000000FFFF        ; 0x18 16-bit code
    dq 0x000092000000FFFF        ; 0x20 16-bit data
gdtr:   dw 39
        dd gdt
ridt:   dw 0x3FF
        dd 0
