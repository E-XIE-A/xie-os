; k64_isr.asm - interrupt entry points for the 64-bit kernel (Stage 2b).
; The CPU jumps here when an interrupt or a crash (exception) happens. Each entry saves what the
; C++ code may overwrite, calls a C++ function, restores everything and returns with iretq.
bits 64
section .text
extern exc_handler
extern irq0_handler
extern irq1_handler
extern irq12_handler
global isr_table
global isr_ignore
global irq0_stub
global irq1_stub
global irq12_stub

%macro ISR_NOERR 1              ; exception where the CPU pushes no error code
isr%1:
    push qword 0                ; fake error code so every exception looks the same
    push qword %1               ; which exception it is
    jmp exc_common
%endmacro
%macro ISR_ERR 1                ; exception where the CPU already pushed an error code
isr%1:
    push qword %1
    jmp exc_common
%endmacro

%assign i 0
%rep 32
  %if i = 8 || i = 10 || i = 11 || i = 12 || i = 13 || i = 14 || i = 17 || i = 30
    ISR_ERR i
  %else
    ISR_NOERR i
  %endif
  %assign i i+1
%endrep

exc_common:                     ; stack now: vector, error code, RIP, CS, RFLAGS, RSP, SS
    mov rdi, [rsp]              ; 1st C++ argument: vector
    mov rsi, [rsp + 8]          ; 2nd: error code
    mov rdx, [rsp + 16]         ; 3rd: the address where it crashed
    and rsp, -16                ; align the stack for C++
    call exc_handler            ; never returns
.stop:
    hlt
    jmp .stop

%macro IRQ_STUB 2               ; name, C++ function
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
IRQ_STUB irq0_stub, irq0_handler    ; timer
IRQ_STUB irq1_stub, irq1_handler    ; keyboard
IRQ_STUB irq12_stub, irq12_handler  ; mouse

isr_ignore:
    iretq

section .data
align 8
isr_table:
%assign i 0
%rep 32
    dq isr %+ i
%assign i i+1
%endrep
