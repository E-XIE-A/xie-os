; hello64.asm - Stage 1 of the XIE 64-bit plan.
; A one-sector boot loader: real mode -> protected mode -> long mode (64-bit),
; then it prints "XIE 64 boot OK" on the screen and on the serial port.
org 0x7C00
bits 16
start:
    cli                         ; no interrupts while we switch modes
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00              ; stack just below this code
    ; --- clear 12 KB at 0x1000 for the three page-table pages ---
    mov di, 0x1000
    mov cx, 0x1800              ; 0x1800 words = 12 KB
    rep stosw                   ; AX is 0, so this writes zeros
    ; --- identity-map the first 2 MB (virtual address = physical address) ---
    mov dword [0x1000], 0x2003  ; PML4[0] -> PDPT at 0x2000 (present, writable)
    mov dword [0x2000], 0x3003  ; PDPT[0] -> PD   at 0x3000
    mov dword [0x3000], 0x0083  ; PD[0]   -> one 2 MB page at 0 (present, writable, "big page")
    lgdt [gdt_ptr]              ; tell the CPU where our segment table is
    mov eax, cr4
    or eax, 0x20                ; CR4.PAE: needed for 64-bit paging
    mov cr4, eax
    mov eax, 0x1000
    mov cr3, eax                ; page-table root
    mov ecx, 0xC0000080         ; EFER register
    rdmsr
    or eax, 0x900               ; bit 8 = long mode enable, bit 11 = no-execute enable
    wrmsr
    mov eax, cr0
    or eax, 0x80000001          ; bit 31 = paging on, bit 0 = protected mode on
    mov cr0, eax
    jmp 0x08:long_start         ; far jump into the 64-bit code segment
bits 64
long_start:
    xor eax, eax
    mov ds, ax                  ; data segments are unused in 64-bit mode
    mov es, ax
    mov ss, ax
    mov rsp, 0x7C00
    lea rsi, [rel msg]          ; RSI is a 64-bit register: proof we are in long mode
    mov rdi, 0xB8000            ; text screen memory
    mov dx, 0x3F8               ; serial port
.next:
    lodsb                       ; AL = next character
    test al, al
    jz .done
    mov ah, 0x1F                ; white on blue
    stosw                       ; write character + colour to the screen
    out dx, al                  ; and send it to the serial port
    jmp .next
.done:
    mov al, 10
    out dx, al
.halt:
    hlt
    jmp .halt
msg: db "XIE 64 boot OK", 0
align 8
gdt:
    dq 0                        ; null entry
    dq 0x00209A0000000000       ; 64-bit code segment (L bit set)
gdt_ptr:
    dw gdt_ptr - gdt - 1
    dd gdt
times 510-($-$$) db 0
dw 0xAA55                       ; boot signature
