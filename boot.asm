; XIE boot loader, two stages in one file.
;   Stage 1 = this first sector (512 bytes, BIOS loads it to 0x7C00). It only reads stage 2 (sectors 1..8) to 0x7E00.
;   Stage 2 = loads the kernel in 16 KB pieces to a low buffer (0x10000) and copies each piece ABOVE 1 MB ("unreal mode"),
;             so the kernel is no longer squeezed under the 640 KB limit. It also asks the BIOS for the font and the 1024x768 screen.
; Build passes: -DKCHUNKS=<number of 32-sector kernel pieces>  -DPROGLBA=<first sector of the 16 KB program block>
KERNEL_DEST equ 0x210000        ; where the kernel image lives (linked there: see build.sh)
PROGS_DEST  equ 0x3E0000        ; where the 8 user programs are put
[org 0x7c00]
[bits 16]

xor ax, ax
mov ds, ax
mov es, ax
mov ss, ax
mov sp, 0x7c00
mov [boot_drive], dl
mov si, dap1
mov ah, 0x42
int 0x13                        ; read stage 2 (sectors 1..8) to 0x7E00
jc disk_error
jmp stage2

disk_error:
    mov si, msg_error
.p: lodsb
    cmp al, 0
    je .h
    mov ah, 0x0e
    int 0x10
    jmp .p
.h: jmp $

boot_drive db 0
msg_error db 'Disk read error!', 0
dap1:
    db 0x10, 0
    dw 8
    dw 0x7E00, 0
    dd 1, 0

times 446-($-$$) db 0           ; (bytes 446..509 hold the partition table when booting from the USB image)
times 510-($-$$) db 0
dw 0xaa55

; ================= stage 2 (at 0x7E00) =================
stage2:
mov ax, 0x0003
int 0x10
cld
mov si, msg_loading
call print_string

; A20 gate (lets us touch memory above 1 MB): BIOS way first, then the fast port
mov ax, 0x2401
int 0x15
in al, 0x92
or al, 2
and al, 0xFE
out 0x92, al

; ---- kernel: KCHUNKS pieces of 32 sectors -> low buffer -> above 1 MB ----
mov dword [dest], KERNEL_DEST
mov dword [dap_lba], 9
mov cx, KCHUNKS
call load_chunks
; ---- user programs: one piece ----
mov dword [dest], PROGS_DEST
mov dword [dap_lba], PROGLBA
mov cx, 1
call load_chunks
jmp after_load

load_chunks:                    ; CX = pieces; reads dap_lba.., copies to [dest]..
.next:
    push cx
    mov si, dap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc disk_error
    call copy_high
    add dword [dest], 16384
    add dword [dap_lba], 32
    pop cx
    loop .next
    ret

; Copy 16 KB from 0x10000 to [dest] (above 1 MB). Briefly enter protected mode to give ES a 4 GB limit, go back to real mode
; (ES keeps the big limit = "unreal mode"), then a 32-bit-address string copy reaches high memory.
copy_high:
    cli
    lgdt [gdt_descriptor]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp short $+2
    mov bx, 0x10
    mov es, bx
    and al, 0xFE
    mov cr0, eax
    jmp short $+2
    mov edi, [dest]
    mov ax, 0x1000
    mov ds, ax                  ; source = 0x1000:0 = linear 0x10000 (DS keeps its normal 64 KB limit)
    xor esi, esi
    mov ecx, 4096
    a32 rep movsd
    xor ax, ax
    mov ds, ax
    mov es, ax                  ; back to a normal 64 KB ES
    sti
    ret

after_load:
; ---- ask the BIOS for things the kernel cannot easily ask for later ----
; 1) the 8x16 text font -> 0x6000   2) a 1024x768 32-bit graphics mode -> framebuffer address and pitch at 0x5F00
; 3) the drive we booted from -> 0x5F10
mov al, [boot_drive]
mov [0x5F10], al
mov dword [0x5F14], 0x544F4F42        ; 'BOOT'
mov dword [0x5F00], 0                 ; no graphics mode yet

mov ax, 0x1130
mov bh, 6
int 0x10                              ; ES:BP -> 8x16 font
push ds
push es
pop ds
mov si, bp
xor ax, ax
mov es, ax
mov di, 0x6000
mov cx, 2048
cld
rep movsw
pop ds
xor ax, ax
mov es, ax

mov di, 0x5000
mov dword [di], 'VBE2'
mov ax, 0x4F00
int 0x10
cmp ax, 0x004F
jne vbe_done
mov si, [0x500E]                      ; far pointer to the list of modes
mov ax, [0x5010]
mov fs, ax
vbe_next:
    mov cx, [fs:si]
    cmp cx, 0xFFFF
    je vbe_done
    add si, 2
    push si
    push cx
    mov di, 0x5200
    mov ax, 0x4F01
    int 0x10
    pop cx
    pop si
    cmp ax, 0x004F
    jne vbe_next
    mov ax, [0x5200]
    and ax, 0x0081                    ; bit 0 = mode supported, bit 7 = linear framebuffer
    cmp ax, 0x0081
    jne vbe_next
    cmp word [0x5212], 1024
    jne vbe_next
    cmp word [0x5214], 768
    jne vbe_next
    cmp byte [0x5219], 32
    jne vbe_next
    cmp byte [0x521B], 6              ; direct colour
    jne vbe_next
    push si
    mov bx, cx
    or bx, 0x4000                     ; ask for the linear framebuffer
    mov ax, 0x4F02
    int 0x10
    pop si
    cmp ax, 0x004F
    jne vbe_next
    mov eax, [0x5228]
    mov [0x5F04], eax                 ; framebuffer address
    movzx eax, word [0x5210]
    mov [0x5F08], eax                 ; bytes per row
    mov dword [0x5F00], 0x21455856    ; 'VXE!' = a mode was set
vbe_done:
cli
lgdt [gdt_descriptor]
mov eax, cr0
or eax, 1
mov cr0, eax
jmp 0x08:protected_mode

print_string:
    lodsb
    cmp al, 0
    je .done
    mov ah, 0x0e
    int 0x10
    jmp print_string
.done:
    ret

msg_loading db 'Loading XIE...', 0
dest dd 0

dap:
    db 0x10
    db 0
    dw 32
    dw 0
    dw 0x1000
dap_lba:
    dd 9
    dd 0

align 8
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
    mov fs, ax
    mov gs, ax
    mov esp, 0x90000
    jmp KERNEL_DEST

times 4608-($-$$) db 0          ; stage 1 (512) + stage 2 (8 sectors = 4096)
