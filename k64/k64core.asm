; k64core.asm - the 64-bit XIE kernel core: boot entry, interrupt and system-call doors, ring 3 entry and exit.
; It replaces kernel_entry.asm and kernel_sec.asm in the 64-bit build. The C++ handlers stay the same:
; every door builds a small "32-bit style register block" (edi, esi, ebp, esp, ebx, edx, ecx, eax, ...) so that
; exception_handler(), syscall_handler() and the box syscalls keep working unchanged for the 32-bit app boxes.

extern kmain
extern __bss_start
extern _end
extern keyboard_handler
extern timer_handler
extern mouse_handler
extern exception_handler
extern syscall_handler
extern g_tss
extern g_cr3_k
global entry32
global keyboard_stub
global timer_stub
global mouse_stub
global enter_user
global leave_user
global user_ctx_save
global user_ctx_restore
global syscall_stub
global isr_table
global paging_off
global paging_on
global spurious7_stub
global spurious15_stub

; ======================= boot entry: the loader jumps here in 32-bit protected mode =======================
section .text.entry progbits alloc exec nowrite align=16
bits 32
entry32:
    cld
    mov esp, 0x3F0000           ; a stack in free memory
    mov edi, __bss_start        ; zero the BSS (a flat binary has no BSS in the file)
    mov ecx, _end
    sub ecx, edi
    shr ecx, 2
    xor eax, eax
    rep stosd
    ; ---- first page tables, only to get into 64-bit mode: 4 GB in 2 MB pages at 0x80000..0x85FFF ----
    mov edi, 0x80000
    mov ecx, 0x6000 / 4
    xor eax, eax
    rep stosd
    mov dword [0x80000], 0x81003
    mov dword [0x81000], 0x82003
    mov dword [0x81008], 0x83003
    mov dword [0x81010], 0x84003
    mov dword [0x81018], 0x85003
    mov edi, 0x82000
    mov eax, 0x83
    mov ecx, 2048
.fill:
    mov [edi], eax
    add eax, 0x200000
    add edi, 8
    loop .fill
    mov eax, boot_gdt_ptr
    lgdt [eax]
    mov eax, cr4
    or eax, 0x20                ; PAE
    mov cr4, eax
    mov eax, 0x80000
    mov cr3, eax
    mov ecx, 0xC0000080         ; EFER: long mode enable + no-execute enable
    rdmsr
    or eax, 0x900
    wrmsr
    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax
    push dword 0x08
    push dword long_entry
    retf
bits 64
long_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    mov rsp, 0x3F0000
    xor ebp, ebp
    call kmain
.halt:
    cli
    hlt
    jmp .halt
align 8
boot_gdt:
    dq 0
    dq 0x00209A0000000000       ; 0x08: 64-bit code
    dq 0x0000920000000000       ; 0x10: data
boot_gdt_ptr:
    dw boot_gdt_ptr - boot_gdt - 1
    dd boot_gdt

; ======================= the doors =======================
section .text
bits 64

%macro PUSH_ALL 0               ; 15 registers, 120 bytes
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
%endmacro
%macro POP_ALL 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
%endmacro
; Stack after PUSH_ALL (offsets from rsp): r15 0, r14 8, r13 16, r12 24, r11 32, r10 40, r9 48, r8 56, rdi 64, rsi 72,
; rbp 80, rbx 88, rdx 96, rcx 104, rax 112, vector 120, error code 128, rip 136, cs 144, rflags 152, rsp 160, ss 168.

; Fills the 32-bit style block at [r12] from the saved registers at [rbp].
; With_vec = 1: exception layout (edi esi ebp esp ebx edx ecx eax vec err eip cs eflags useresp ss).
; With_vec = 0: system call and timer layout (the same without vec and err).
%macro MKBLOCK 1
    mov eax, [rbp + 64]
    mov [r12 + 0], eax          ; edi
    mov eax, [rbp + 72]
    mov [r12 + 4], eax          ; esi
    mov eax, [rbp + 80]
    mov [r12 + 8], eax          ; ebp
    mov eax, [rbp + 160]
    mov [r12 + 12], eax         ; esp (the program's stack pointer)
    mov eax, [rbp + 88]
    mov [r12 + 16], eax         ; ebx
    mov eax, [rbp + 96]
    mov [r12 + 20], eax         ; edx
    mov eax, [rbp + 104]
    mov [r12 + 24], eax         ; ecx
    mov eax, [rbp + 112]
    mov [r12 + 28], eax         ; eax
%if %1
    mov eax, [rbp + 120]
    mov [r12 + 32], eax         ; vector
    mov eax, [rbp + 128]
    mov [r12 + 36], eax         ; error code
    mov eax, [rbp + 136]
    mov [r12 + 40], eax         ; eip
    mov eax, [rbp + 144]
    mov [r12 + 44], eax         ; cs
    mov eax, [rbp + 152]
    mov [r12 + 48], eax         ; eflags
    mov eax, [rbp + 160]
    mov [r12 + 52], eax         ; useresp
    mov eax, [rbp + 168]
    mov [r12 + 56], eax         ; ss
%else
    mov eax, [rbp + 136]
    mov [r12 + 32], eax         ; eip
    mov eax, [rbp + 144]
    mov [r12 + 36], eax         ; cs
    mov eax, [rbp + 152]
    mov [r12 + 40], eax         ; eflags
    mov eax, [rbp + 160]
    mov [r12 + 44], eax         ; useresp
    mov eax, [rbp + 168]
    mov [r12 + 48], eax         ; ss
%endif
%endmacro

; Copies the registers a handler may have changed (the system call answer is in eax) back into the saved registers.
%macro BACKBLOCK 0
    mov eax, [r12 + 0]
    mov [rbp + 64], rax
    mov eax, [r12 + 4]
    mov [rbp + 72], rax
    mov eax, [r12 + 16]
    mov [rbp + 88], rax
    mov eax, [r12 + 20]
    mov [rbp + 96], rax
    mov eax, [r12 + 24]
    mov [rbp + 104], rax
    mov eax, [r12 + 28]
    mov [rbp + 112], rax
%endmacro

; int 0x80 from a program (a 32-bit program in compatibility mode): eax = number, ebx = argument; the answer goes back in eax.
syscall_stub:
    push qword 0                ; fake error code and vector so the saved layout is the same everywhere
    push qword 0x80
    PUSH_ALL
    mov rbp, rsp
    sub rsp, 64
    and rsp, -16
    mov r12, rsp
    MKBLOCK 0
    cld
    mov rdi, r12
    call syscall_handler
    BACKBLOCK
    mov rsp, rbp
    POP_ALL
    add rsp, 16
    iretq

; the timer: 100 times a second. timer_handler(esp) wants a pointer to a "pushad-style" block (it reads eip and cs from it).
timer_stub:
    push qword 0
    push qword 0x20
    PUSH_ALL
    mov rbp, rsp
    sub rsp, 64
    and rsp, -16
    mov r12, rsp
    MKBLOCK 0
    cld
    mov rdi, r12
    call timer_handler          ; (the answer, a new stack for task switching, is not used: only one task exists)
    mov rsp, rbp
    POP_ALL
    add rsp, 16
    iretq

%macro SIMPLE_IRQ 2             ; name, C++ function: save the registers C++ may overwrite, call, restore
%1:
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    cld
    call %2
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    iretq
%endmacro
; (stack alignment: the CPU aligns rsp to 16 before pushing its 5 words; our 9 pushes make it 16-aligned again at the call)
SIMPLE_IRQ keyboard_stub, keyboard_handler
SIMPLE_IRQ mouse_stub, mouse_handler

spurious7_stub:
    iretq
spurious15_stub:
    push rax
    mov al, 0x20
    out 0x20, al
    pop rax
    iretq

; ---- CPU exceptions 0..31: some push an error code, the others get a fake 0 ----
%macro ISR_NOERR 1
isr%1:
    push qword 0
    push qword %1
    jmp isr_common
%endmacro
%macro ISR_ERR 1
isr%1:
    push qword %1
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
    PUSH_ALL
    mov rbp, rsp
    sub rsp, 64
    and rsp, -16
    mov r12, rsp
    MKBLOCK 1
    cld
    mov rdi, r12
    call exception_handler      ; does not come back when it kills a program
    mov rsp, rbp
    POP_ALL
    add rsp, 16
    iretq

; ---- ring 3 entry and exit ----
; int enter_user(unsigned entry, unsigned user_esp, unsigned page_dir): arguments arrive in edi, esi, edx.
enter_user:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [saved_rsp], rsp        ; leave_user comes back to exactly this stack
    mov [g_tss + 4], rsp        ; TSS.rsp0: when ring 3 is interrupted the CPU switches to this stack
    mov eax, edi                ; entry point
    mov ebx, esi                ; the program's stack
    mov ecx, edx
    mov cr3, rcx                ; the page tables of this program
    push qword 0x23             ; the 5 values "iretq" pops: SS (user data segment)
    push rbx                    ;   RSP of the program
    push qword 0x202            ;   RFLAGS: interrupts on
    push qword 0x1B             ;   CS: the 32-bit compatibility-mode user code segment
    push rax                    ;   RIP
    mov cx, 0x23
    mov ds, cx
    mov es, cx
    mov fs, cx
    mov gs, cx
    iretq

; void leave_user(int code): returns from enter_user
leave_user:
    mov eax, edi
    mov ecx, [g_cr3_k]
    mov cr3, rcx                ; back to the kernel's own page tables
    mov cx, 0x10
    mov ds, cx
    mov es, cx
    mov fs, cx
    mov gs, cx
    mov rsp, [saved_rsp]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    sti
    ret

; void user_ctx_save(unsigned out[3]) / user_ctx_restore(const unsigned in[3]): see kernel_sec.asm for why (nested boxes)
user_ctx_save:
    mov rax, [saved_rsp]
    mov [rdi], eax
    mov rax, [g_tss + 4]
    mov [rdi + 4], eax
    mov rax, cr3
    mov [rdi + 8], eax
    ret
user_ctx_restore:
    mov eax, [rdi]
    mov [saved_rsp], rax
    mov eax, [rdi + 4]
    mov [g_tss + 4], rax
    mov eax, [rdi + 8]
    mov cr3, rax
    ret

paging_off:                     ; (long mode cannot switch paging off: just use the kernel tables)
    mov eax, [g_cr3_k]
    mov cr3, rax
    ret

paging_on:                      ; paging and NX are already on in long mode: load the kernel tables, make read-only pages binding for ring 0
    mov eax, [g_cr3_k]
    mov cr3, rax
    mov rax, cr0
    or rax, 0x10000             ; CR0.WP
    mov cr0, rax
    ret

section .data
align 8
isr_table:
%assign n 0
%rep 32
    dd isr %+ n
  %assign n n + 1
%endrep

section .bss
saved_rsp: resq 1
