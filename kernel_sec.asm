; XIE security core, assembly part: ring 3 entry/exit, the int 0x80 system-call door, and the CPU exception doors.
; (Lesson with every line explained: docs/security-lesson-1.md)
[bits 32]

[extern exception_handler]
[extern syscall_handler]
[extern g_tss]
[global enter_user]
[global leave_user]
[global user_ctx_save]
[global user_ctx_restore]
[global syscall_stub]
[global isr_table]
[global paging_off]
[global paging_on]
[extern g_cr3_k]
[extern g_pae_on]

PAGE_DIR_K equ 0x3FB000          ; the always-on KERNEL page directory (see build_page_tables)
PAGE_DIR equ 0x3F8000            ; the page directory built by init_security() in kernel.cpp

section .text

; int enter_user(unsigned entry, unsigned user_esp, unsigned page_dir)
; Switches the CPU to ring 3 and starts running a program. Comes back (as if returning from this function) when the
; program calls exit, or crashes (leave_user does the "return").
enter_user:
    push ebp                     ; save the registers the C++ rules say we must give back unchanged
    push ebx
    push esi
    push edi
    mov [saved_esp], esp         ; remember where our stack is: leave_user restores exactly this
    mov eax, [esp + 20]          ; argument 1: where the program starts (return address + 4 saved registers = 20 bytes up)
    mov ebx, [esp + 24]          ; argument 2: the program's own stack top
    mov [g_tss + 4], esp         ; TSS.esp0: when something interrupts ring 3, the CPU switches to THIS stack
    mov ecx, cr4
    or ecx, 0x10                 ; CR4.PSE: allow 4 MB pages
    mov cr4, ecx
    mov ecx, [esp + 28]          ; argument 3: which page tables to use (the normal user one, or the browser sandbox)
    mov cr3, ecx                 ; tell the CPU where the page tables are
    mov ecx, cr0
    or ecx, 0x80000000           ; CR0.PG: paging ON. From now on user code can only touch pages marked "user".
    mov cr0, ecx
    push dword 0x23              ; the 5 values "iretd" pops to enter ring 3: SS (user data segment, RPL 3)
    push ebx                     ;   ESP of the program
    push dword 0x202             ;   EFLAGS: bit 9 = interrupts enabled, bit 1 is always 1; IOPL = 0
    push dword 0x1B              ;   CS (user code segment, RPL 3)
    push eax                     ;   EIP: first instruction of the program
    mov cx, 0x23
    mov ds, cx                   ; data segments = user data (flat, but marked ring 3)
    mov es, cx
    mov fs, cx
    mov gs, cx
    iretd                        ; "return" into ring 3

; void leave_user(int code)   (never returns to its caller; it returns from enter_user instead)
leave_user:
    mov eax, [esp + 4]           ; the exit code becomes enter_user's return value
    mov ecx, [g_cr3_k]           ; back to the kernel's own page tables (paging itself stays ON: it protects the kernel)
    mov cr3, ecx
    mov cx, 0x10                 ; kernel data segments again
    mov ds, cx
    mov es, cx
    mov fs, cx
    mov gs, cx
    mov esp, [saved_esp]         ; throw away everything the interrupt/exception pushed
    pop edi
    pop esi
    pop ebx
    pop ebp
    sti                          ; interrupts were off inside the handler; the normal code runs with them on
    ret

; void user_ctx_save(unsigned out[3]) / user_ctx_restore(const unsigned in[3])
; enter_user keeps ONE saved stack pointer, one TSS stack and one CR3. When a ring 3 program (the page renderer) asks the kernel for something
; that itself runs another box (a secure download), the inner enter_user/leave_user would overwrite them and the first program would come back
; to the wrong place with the wrong page tables. So the kernel saves them before the inner box runs and puts them back after.
user_ctx_save:
    mov eax, [esp + 4]
    mov ecx, [saved_esp]
    mov [eax], ecx
    mov ecx, [g_tss + 4]
    mov [eax + 4], ecx
    mov ecx, cr3
    mov [eax + 8], ecx
    ret
user_ctx_restore:
    mov eax, [esp + 4]
    mov ecx, [eax]
    mov [saved_esp], ecx
    mov ecx, [eax + 4]
    mov [g_tss + 4], ecx
    mov ecx, [eax + 8]
    mov cr3, ecx
    ret

; void paging_off()  (used when a window is closed while its program still runs)
paging_off:
    mov eax, [g_cr3_k]
    mov cr3, eax
    ret

; void paging_on()  turns paging on for good with the kernel page tables: page 0 is unmapped (NULL pointers fault) and the kernel's
; own code is read-only (CR0.WP makes even ring 0 obey it), so a bug or attacker cannot rewrite the kernel's instructions.
paging_on:
    mov eax, cr4
    or eax, 0x10                 ; CR4.PSE: 4 MB pages (old tables; PAE tables ignore it)
    cmp dword [g_pae_on], 0
    je .nopae
    or eax, 0x20                 ; CR4.PAE: 64-bit page table entries, which have the NX ("no execute") bit
    mov cr4, eax
    mov ecx, 0xC0000080          ; EFER (a model-specific register)
    rdmsr
    or eax, 0x800                ; EFER.NXE: the CPU now obeys the NX bit of page table entries
    wrmsr
    jmp .go
.nopae:
    mov cr4, eax
.go:
    mov eax, [g_cr3_k]
    mov cr3, eax
    mov eax, cr0
    or eax, 0x80010000           ; CR0.PG (paging) + CR0.WP (write protect, also for ring 0)
    mov cr0, eax
    ret

; int 0x80 lands here. eax = system call number, ebx = argument; the answer goes back in eax.
syscall_stub:
    pushad                       ; save all registers of the program (this is the "register block" C sees)
    cld
    push esp                     ; pass a pointer to that block to the C function
    call syscall_handler
    add esp, 4
    popad                        ; (the handler may have changed the saved eax: that is the return value)
    iretd

; ---- CPU exceptions 0..31. Some push an error code, the others get a fake 0 so the layout is always the same ----
%macro ISR_NOERR 1
isr%1:
    push dword 0
    push dword %1
    jmp isr_common
%endmacro
%macro ISR_ERR 1
isr%1:
    push dword %1
    jmp isr_common
%endmacro

%assign n 0
%rep 32
  %if n == 8 || n == 10 || n == 11 || n == 12 || n == 13 || n == 14 || n == 17 || n == 21 || n == 29 || n == 30
    ISR_ERR n
  %else
    ISR_NOERR n
  %endif
  %assign n n + 1
%endrep

isr_common:
    pushad
    cld
    push esp
    call exception_handler       ; does not come back when it kills a program
    add esp, 4
    popad
    add esp, 8                   ; drop vector number + error code
    iretd

section .data
isr_table:
%assign n 0
%rep 32
    dd isr %+ n
  %assign n n + 1
%endrep

section .bss
saved_esp: resd 1

; A "spurious" interrupt: the interrupt controller sometimes raises IRQ 7 (or 15) with nothing behind it. IRQ 7 must simply be ignored (no end-of-interrupt!).
; IRQ 15 comes from the second controller: it needs no end-of-interrupt either, but the FIRST controller, which saw the cascade line, needs one.
[global spurious7_stub]
[global spurious15_stub]
spurious7_stub:
    iretd
spurious15_stub:
    push eax
    mov al, 0x20
    out 0x20, al
    pop eax
    iretd
