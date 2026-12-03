; ISR assembly stubs and common handler.
; defines macros for generating ISR entry points, then includes the
; auto-generated stub invocations and handles the common save/restore logic.

BITS 32

extern isr_handler

; kernel data segment selector, must match GDT_KERNEL_DATA in gdt.h.
%define GDT_KERNEL_DATA   0x10
%define GDT_KERNEL_PERCPU 0x40 ; cpu/gdt.h: FS points at the cpu_t of the core


; macro for interrupts that do NOT push an error code.
; pushes a dummy zero error code so the stack layout is uniform.
%macro ISR_NOERRORCODE 1

global isr_stub_%1
isr_stub_%1:
    push 0              ; push dummy error code
    push %1             ; push interrupt vector number
    jmp isr_common

%endmacro


; macro for interrupts that DO push an error code.
; the CPU has already pushed the error code before entering.
%macro ISR_ERRORCODE 1

global isr_stub_%1
isr_stub_%1:
                        ; CPU already pushed the error code
    push %1             ; push interrupt vector number
    jmp isr_common

%endmacro


; include the auto-generated stub invocations for all 256 vectors
%include "isr_gen.inc"


; common ISR handler, saves register state, calls C handler, restores state.
isr_common:
    cld                 ; the C code expects the direction flag clear
    pusha               ; push eax, ecx, edx, ebx, esp, ebp, esi, edi

    xor eax, eax        ; save the current data segment selector
    mov ax, ds
    push eax

    mov ax, GDT_KERNEL_DATA ; load kernel data segment selector
    mov ds, ax
    mov es, ax
    mov ax, GDT_KERNEL_PERCPU ; FS: the per-CPU data (kernel/cpu/cpu.h)
    mov fs, ax
    ; GS is left alone: it holds the user's TLS segment (gdt_set_tls),
    ; and the kernel does not use it

    push esp            ; pass pointer to registers struct as argument
    call isr_handler
    add esp, 4          ; clean up the argument

; the return half of isr_common. a forked child comes here from
; isr_fork_return, with ESP at a copy of its parent's saved registers.
global isr_exit
isr_exit:
    pop eax             ; restore the original data segment selector
    mov ds, ax
    mov es, ax
    test byte [esp + 44], 3 ; the CS of the frame (after the registers, vector, error, eip)
    jz .to_kernel       ; the kernel keeps FS on the per-CPU data
    mov fs, ax          ; user mode: FS is the user's data segment
.to_kernel:

    popa                ; restore general-purpose registers
    add esp, 8          ; remove interrupt number and error code from stack
    iret                ; return from interrupt (pops eip, cs, eflags, esp, ss)

; a fork child starts here (arch_setup_fork_stack): ESP is at its saved
; registers. scheduler_tail releases the scheduler lock that the switch to
; it holds, then the child returns to user mode as from the syscall.
extern scheduler_tail
global isr_fork_return
isr_fork_return:
    call scheduler_tail
    jmp isr_exit
