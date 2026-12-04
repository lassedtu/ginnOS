; src/arch/x86/asm64/syscall.asm
; the entry for the syscall instruction (x86_64).
;
; syscall puts the user RIP in RCX and the user RFLAGS in R11, loads the
; kernel CS and SS from STAR, clears the flags in SFMASK (IF among them) and
; jumps here. it does not change RSP. this entry does swapgs (GS then points
; at the cpu_t of the core), keeps the user RSP in the cpu_t, changes to the
; kernel stack of the process (cpu_t kernel_sp, set with the TSS RSP0),
; makes the same frame as an interrupt from user mode (vector
; SYSCALL_VECTOR), and goes on in isr_common after its swapgs. the return is
; with iretq, the same as for an interrupt, so fork, signals and execve work
; on one kind of frame.
;
; interrupts stay off until the user RSP is on the kernel stack, so the
; scratch word in the cpu_t is not used twice.

BITS 64

GDT_USER_DATA  equ 0x1B         ; gdt.h
GDT_USER_CODE  equ 0x23
SYSCALL_VECTOR equ 0x80         ; kernel/syscall/syscall.h
CPU_KERNEL_SP  equ 8            ; kernel/cpu/cpu.h
CPU_USER_SP    equ 16

extern isr_common_kernel_gs

global syscall_entry

section .text

syscall_entry:
    swapgs
    mov [gs:CPU_USER_SP], rsp
    mov rsp, [gs:CPU_KERNEL_SP]

    push qword GDT_USER_DATA    ; ss
    push qword [gs:CPU_USER_SP] ; rsp
    push r11                    ; rflags
    push qword GDT_USER_CODE    ; cs
    push rcx                    ; rip
    push qword 0                ; error code
    push qword SYSCALL_VECTOR   ; vector number

    ; the frame is on the kernel stack: interrupts can come again, as with
    ; the int 0x80 trap gate on i686
    sti
    jmp isr_common_kernel_gs
