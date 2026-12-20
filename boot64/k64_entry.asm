; k64_entry.asm - Stage 2a: the first 64-bit XIE kernel entry.
; XIE's normal boot loader (boot.asm, unchanged) loads this at 0x210000 in 32-bit protected mode
; with flat segments, interrupts off and the VBE screen already set. This code builds 64-bit page
; tables, switches the CPU to long mode and calls the C++ function at 0x210200.
org 0x210000
bits 32
entry32:
    cld
    ; --- page tables at 0x80000: PML4, PDPT, then 4 page directories (4 GB in 2 MB pages) ---
    mov edi, 0x80000
    mov ecx, 0x6000 / 4         ; 6 pages = 24 KB, counted in dwords
    xor eax, eax
    rep stosd                   ; zero them all
    mov dword [0x80000], 0x81003            ; PML4[0] -> PDPT (present, writable)
    mov dword [0x81000], 0x82003            ; PDPT[0] -> PD for 0..1 GB
    mov dword [0x81008], 0x83003            ; PDPT[1] -> PD for 1..2 GB
    mov dword [0x81010], 0x84003            ; PDPT[2] -> PD for 2..3 GB
    mov dword [0x81018], 0x85003            ; PDPT[3] -> PD for 3..4 GB (the screen lives up here)
    mov edi, 0x82000
    mov eax, 0x83               ; first 2 MB page: address 0, present + writable + "big page"
    mov ecx, 2048               ; 2048 pages x 2 MB = 4 GB
.fill:
    mov [edi], eax              ; low half of the page-table entry
    add eax, 0x200000           ; next 2 MB
    add edi, 8                  ; entries are 8 bytes wide (the high half stays 0)
    loop .fill
    lgdt [gdt_ptr]
    mov eax, cr4
    or eax, 0x20                ; PAE
    mov cr4, eax
    mov eax, 0x80000
    mov cr3, eax
    mov ecx, 0xC0000080         ; EFER
    rdmsr
    or eax, 0x900               ; long mode enable + no-execute enable
    wrmsr
    mov eax, cr0
    or eax, 0x80000000          ; paging on (protected mode is already on)
    mov cr0, eax
    push dword 0x08             ; selector of the 64-bit code segment
    push dword long_entry
    retf                        ; "return" far = jump into 64-bit code
bits 64
long_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    mov rsp, 0x3F0000           ; a stack in free memory
    mov rax, 0x210200
    call rax                    ; the C++ kernel
.halt:
    hlt
    jmp .halt
align 8
gdt:
    dq 0
    dq 0x00209A0000000000       ; 0x08: 64-bit code
    dq 0x0000920000000000       ; 0x10: data
gdt_ptr:
    dw gdt_ptr - gdt - 1
    dd gdt
times 0x200-($-$$) db 0
