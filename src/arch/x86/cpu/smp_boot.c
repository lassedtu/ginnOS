/**
 * @file smp_boot.c
 * @brief start the other cores (application processors) of an x86 machine.
 *
 * a core that gets INIT and then a startup IPI (SIPI) starts in real mode
 * at a page below 1 MiB that the SIPI gives. the trampoline
 * (asm/ap_trampoline.asm, asm64/ap_trampoline.asm) is copied to that page.
 * it changes to protected mode (and to long mode on x86_64) with a
 * temporary page table, and jumps to smp_ap_entry() on the stack of the
 * core. the temporary page table is a copy of the kernel half of the
 * kernel's tables, with the trampoline page also at its own address. the
 * sequence is from the Intel SDM, volume 3, 8.4, as in Linux's smpboot.c.
 *
 * the boot core starts one core at a time and waits for it, so one data
 * block in the trampoline page is enough.
 */

#include "arch/arch.h"
#include "arch/arch_cpu.h"
#include "arch/x86/cpu/apic.h"
#include "arch/x86/cpu/double_fault.h"
#include "arch/x86/cpu/gdt.h"
#include "arch/x86/cpu/idt.h"
#include "arch/x86/cpu/paging.h"
#include "arch/x86/cpu/pat.h"
#include "common/memory.h"
#include "drivers/pit/pit.h"
#include "kernel/assert.h"
#include "kernel/cpu/cpu.h"
#include "kernel/memory/pmm.h"
#include "kernel/process/process.h"
#include "kernel/syscall/syscall.h"

// the highest page a SIPI can give (the vector is the page number)
#define LOW_PAGE_LIMIT 0x100u

#define CR4_PCIDE   (1u << 17) // only allowed in long mode
#define MSR_EFER    0xC0000080u
#define EFER_LMA    (1u << 10) // set by the CPU, not by software

// the waits of the start sequence (Intel SDM, volume 3, 8.4.4.1)
#define INIT_WAIT_US    10000u
#define STARTUP_WAIT_US 200u
#define ANSWER_WAIT_US  100000u
#define POLL_US         100u

/** the data block at ap_trampoline_data; the trampoline reads it */
typedef struct
{
    uint32_t cr0;   // loaded last: it turns on paging
    uint32_t cr3;   // the temporary page table, below 4 GiB
    uint32_t cr4;
    uint32_t efer;  // x86_64: the low half of EFER, with LME
    uint64_t stack; // the top of the stack of the core
    uint64_t cpu;   // the cpu_t of the core, the argument of the entry
    uint64_t entry; // smp_ap_entry
} trampoline_data_t;

extern const uint8_t ap_trampoline_start[];
extern const uint8_t ap_trampoline_end[];
extern const uint8_t ap_trampoline_data[];

static uint32_t trampoline_page; // physical address, 0 if there is none
static phys_addr_t temporary_root;
static volatile trampoline_data_t *data;

// the double-fault stack of each core other than the boot core (the
// bottom; the boot core uses a static stack)
static uintptr_t double_fault_stacks[CPU_MAX];

void smp_ap_entry(cpu_t *cpu) __attribute__((noreturn));

static uintptr_t read_cr0(void)
{
    uintptr_t value;
    __asm__ volatile("mov %%cr0, %0" : "=r"(value));
    return value;
}

static uintptr_t read_cr4(void)
{
    uintptr_t value;
    __asm__ volatile("mov %%cr4, %0" : "=r"(value));
    return value;
}

void arch_smp_reserve(void)
{
    // the highest free page below 1 MiB; the memory map keeps the BIOS
    // areas out of the PMM, and page 0 is never free
    for (uint32_t page = LOW_PAGE_LIMIT - 1; page > 0; page--)
    {
        if (pmm_is_page_free(page) && pmm_claim_pages(page, 1))
        {
            trampoline_page = page * PAGE_SIZE;
            return;
        }
    }
}

bool arch_smp_prepare(cpu_t *boot)
{
    if (!apic_active() || trampoline_page == 0)
    {
        return false;
    }
    boot->apic_id = apic_id();

    size_t size = (size_t)(ap_trampoline_end - ap_trampoline_start);
    KASSERT(size <= PAGE_SIZE, "smp: the trampoline is larger than a page");
    uint8_t *page = phys_to_virt(trampoline_page);
    memcpy(page, ap_trampoline_start, size);
    data = (volatile trampoline_data_t *)(page + (ap_trampoline_data - ap_trampoline_start));

    temporary_root = paging_clone_directory();
    if (temporary_root == 0)
    {
        return false;
    }
    if (!paging_map_in(temporary_root, trampoline_page, trampoline_page, PTE_KERNEL_RW))
    {
        paging_free_directory(temporary_root);
        temporary_root = 0;
        return false;
    }
#ifdef __x86_64__
    // the trampoline loads CR3 in 32-bit mode
    KASSERT(temporary_root <= 0xFFFFF000u, "smp: the temporary page table is above 4 GiB");
#endif

    // the other cores use the same paging and FPU settings as the boot core
    data->cr0 = (uint32_t)read_cr0();
    data->cr3 = (uint32_t)temporary_root;
    data->cr4 = (uint32_t)read_cr4() & ~CR4_PCIDE;
#ifdef __x86_64__
    uint32_t low;
    uint32_t high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(MSR_EFER));
    data->efer = low & ~EFER_LMA;
#else
    data->efer = 0;
#endif
    data->entry = (uintptr_t)smp_ap_entry;
    return true;
}

bool arch_cpu_start(cpu_t *cpu)
{
    if (double_fault_stacks[cpu->index] == 0)
    {
        double_fault_stacks[cpu->index] =
            (uintptr_t)pmm_alloc_contiguous(KERNEL_STACK_SIZE / PAGE_SIZE);
        if (double_fault_stacks[cpu->index] == 0)
        {
            return false;
        }
    }

    data->stack = cpu->idle_stack + KERNEL_STACK_SIZE;
    data->cpu = (uintptr_t)cpu;

    // the data must be in memory before the core can read it; the IPI is
    // a write to device memory, which comes after the writes above on x86,
    // but the compiler must not move them
    __atomic_thread_fence(__ATOMIC_SEQ_CST);

    if (!apic_send_init(cpu->apic_id))
    {
        return false;
    }
    pit_delay_us(INIT_WAIT_US);

    for (int attempt = 0; attempt < 2; attempt++)
    {
        if (__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        {
            break;
        }
        if (!apic_send_startup(cpu->apic_id, trampoline_page))
        {
            return false;
        }
        pit_delay_us(STARTUP_WAIT_US);
    }

    for (uint32_t waited = 0; waited < ANSWER_WAIT_US; waited += POLL_US)
    {
        if (__atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE))
        {
            return true;
        }
        pit_delay_us(POLL_US);
    }
    return __atomic_load_n(&cpu->online, __ATOMIC_ACQUIRE);
}

void arch_smp_finish(bool all_started)
{
    // a core that did not answer can still start late and use the
    // trampoline and the temporary page table, so they stay
    if (!all_started || temporary_root == 0)
    {
        return;
    }

    // the trampoline page is not part of the table: take it out before
    // the table and its frames are freed
    paging_unmap_in(temporary_root, trampoline_page);
    paging_free_directory(temporary_root);
    temporary_root = 0;
}

void arch_cpu_send_ipi(const cpu_t *cpu, arch_ipi_t ipi)
{
    switch (ipi)
    {
    case ARCH_IPI_TLB_FLUSH:
        apic_send_ipi((uint8_t)cpu->apic_id, TLB_FLUSH_VECTOR);
        break;
    case ARCH_IPI_RESCHEDULE:
        apic_send_ipi((uint8_t)cpu->apic_id, RESCHEDULE_VECTOR);
        break;
    case ARCH_IPI_STOP:
        // the NMI handler halts when a panic is in progress
        apic_send_nmi((uint8_t)cpu->apic_id);
        break;
    }
}

/**
 * the first C code of a core other than the boot core. the trampoline
 * jumps here with the temporary page table, interrupts off, and the stack
 * of the core. never returns.
 * @param cpu the cpu_t of the core.
 */
void smp_ap_entry(cpu_t *cpu)
{
    paging_switch_directory(paging_directory_address());

    // the GDT before the per-CPU base: on i686 the base is in the GDT
    gdt_initialize(cpu->index);
    arch_cpu_set_base(cpu);
    idt_load_core();

    pat_init();
    arch_fpu_init_core();
    syscall_init_core();
    double_fault_init_core(cpu->index, double_fault_stacks[cpu->index] + KERNEL_STACK_SIZE);
    bool has_timer = apic_init_ap();

    cpu_ap_main(cpu, has_timer);
}
