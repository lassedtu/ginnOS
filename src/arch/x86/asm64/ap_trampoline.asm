; the start code of the other cores (application processors), x86_64.
;
; smp_boot.c copies the bytes from ap_trampoline_start to ap_trampoline_end
; to a page below 1 MiB and sends a startup IPI with that page. the core
; starts here in real mode with CS = page / 16 and IP = 0. the code uses
; only offsets from ap_trampoline_start, so it runs at any page.
;
; the core loads the temporary GDT below and goes to protected mode. it
; loads CR4 (with PAE), CR3 (a temporary PML4 that maps this page at its
; own address and the kernel half as usual), EFER (with LME) and CR0
; (paging on) from the data block, which puts it in long mode. a far jump
; to the 64-bit code segment ends the change, and the core jumps to the
; kernel entry on its own stack.

BITS 16

section .rodata

global ap_trampoline_start
global ap_trampoline_end
global ap_trampoline_data

%define OFFSET(label) ((label) - ap_trampoline_start)

%define MSR_EFER 0xC0000080

ap_trampoline_start:
    cli
    cld
    mov ax, cs
    mov ds, ax
    movzx ebx, ax
    shl ebx, 4                          ; ebx: the physical address of the page

    ; the GDTR and the far pointers need linear addresses; the page can be
    ; at any address, so write them here
    lea eax, [ebx + OFFSET(gdt)]
    mov [OFFSET(gdtr) + 2], eax
    lea eax, [ebx + OFFSET(protected_mode)]
    mov [OFFSET(far_pointer)], eax
    lea eax, [ebx + OFFSET(long_mode)]
    mov [OFFSET(far_pointer_64)], eax

    o32 lgdt [OFFSET(gdtr)]

    mov eax, cr0
    or eax, 1                           ; PE
    mov cr0, eax
    jmp dword far [OFFSET(far_pointer)]

BITS 32

protected_mode:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax

    mov eax, [ebx + OFFSET(data_cr4)]
    mov cr4, eax
    mov eax, [ebx + OFFSET(data_cr3)]
    mov cr3, eax
    mov ecx, MSR_EFER
    mov eax, [ebx + OFFSET(data_efer)]
    xor edx, edx
    wrmsr
    mov eax, [ebx + OFFSET(data_cr0)]
    mov cr0, eax                        ; paging on: long mode, 32-bit code
    jmp far [ebx + OFFSET(far_pointer_64)]

BITS 64

long_mode:
    ; the high halves of the registers are not defined after the change
    ; of mode; a 32-bit move clears the high half of rbx
    mov ebx, ebx
    mov rsp, [rbx + OFFSET(data_stack)]
    mov rdi, [rbx + OFFSET(data_cpu)]
    mov rax, [rbx + OFFSET(data_entry)]

    ; the stack top is 16-byte aligned; with the empty return address the
    ; stack is as a call gives it
    push 0
    jmp rax

align 8
gdt:
    dq 0
    dq 0x00CF9A000000FFFF               ; 0x08: code, 32-bit, base 0, 4 GiB
    dq 0x00CF92000000FFFF               ; 0x10: data, base 0, 4 GiB
    dq 0x00AF9A000000FFFF               ; 0x18: code, 64-bit
gdt_end:

gdtr:
    dw gdt_end - gdt - 1
    dd 0

far_pointer:
    dd 0
    dw 0x08

far_pointer_64:
    dd 0
    dw 0x18

; the data block: trampoline_data_t in smp_boot.c
align 8
ap_trampoline_data:
data_cr0:   dd 0
data_cr3:   dd 0
data_cr4:   dd 0
data_efer:  dd 0
data_stack: dq 0
data_cpu:   dq 0
data_entry: dq 0

ap_trampoline_end:
