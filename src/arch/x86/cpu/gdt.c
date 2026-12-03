/**
 * the i686 GDT and TSS. the x86_64 kernel uses gdt64.c.
 */

#ifndef __x86_64__

#include "gdt.h"
#include "common/memory.h"
#include "kernel/cpu/cpu.h"

struct gdt_entry
{
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_middle;
    uint8_t access;
    uint8_t granularity;
    uint8_t base_high;
} __attribute__((packed));

struct gdt_ptr
{
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

/**
 * x86 Task State Segment.
 * only SS0 and ESP0 are used; the rest is zeroed but must be present
 * for the CPU to accept the TSS as valid.
 */
struct tss_entry
{
    uint32_t prev_tss;
    uint32_t esp0;
    uint32_t ss0;
    uint32_t esp1;
    uint32_t ss1;
    uint32_t esp2;
    uint32_t ss2;
    uint32_t cr3;
    uint32_t eip;
    uint32_t eflags;
    uint32_t eax;
    uint32_t ecx;
    uint32_t edx;
    uint32_t ebx;
    uint32_t esp;
    uint32_t ebp;
    uint32_t esi;
    uint32_t edi;
    uint32_t es;
    uint32_t cs;
    uint32_t ss;
    uint32_t ds;
    uint32_t fs;
    uint32_t gs;
    uint32_t ldt;
    uint16_t trap;
    uint16_t iomap_base;
} __attribute__((packed));

extern void gdt_flush(uint32_t);
extern void tss_flush(void);

#define GDT_ENTRIES 9

// each core has its own GDT: its TSS, its per-CPU segment and the TLS
// segment of the thread that runs on it are different
static struct gdt_entry gdts[CPU_MAX][GDT_ENTRIES];
static struct tss_entry tsses[CPU_MAX];

// the double-fault task's TSS of each core (GDT index 6)
static struct tss_entry double_fault_tsses[CPU_MAX];

static void gdt_set_entry(struct gdt_entry *gdt, int index, uint32_t base, uint32_t limit,
                          uint8_t access, uint8_t granularity)
{
    gdt[index].base_low = base & 0xFFFF;
    gdt[index].base_middle = (base >> 16) & 0xFF;
    gdt[index].base_high = (base >> 24) & 0xFF;

    gdt[index].limit_low = limit & 0xFFFF;
    gdt[index].granularity = (limit >> 16) & 0x0F;
    gdt[index].granularity |= granularity & 0xF0;

    gdt[index].access = access;
}

static void tss_install(uint32_t core, int index)
{
    struct tss_entry *tss = &tsses[core];
    uint32_t base = (uint32_t)(uintptr_t)tss;
    uint32_t limit = sizeof(*tss) - 1;

    memset(tss, 0, sizeof(*tss));

    tss->ss0 = GDT_KERNEL_DATA;
    tss->esp0 = 0; /* set properly before entering ring 3 */
    tss->iomap_base = sizeof(*tss);

    /* TSS descriptor: access byte = 0x89 (present, DPL 0, TSS type 9 = available 32-bit TSS) */
    gdt_set_entry(gdts[core], index, base, limit, 0x89, 0x00);
}

void gdt_initialize(uint32_t core)
{
    struct gdt_entry *gdt = gdts[core];
    struct gdt_ptr gp;
    gp.limit = sizeof(gdts[core]) - 1;
    gp.base = (uint32_t)(uintptr_t)gdt;

    /* index 0: null descriptor */
    gdt_set_entry(gdt, 0, 0, 0, 0, 0);

    /* index 1: kernel code DPL 0, executable, readable */
    gdt_set_entry(gdt, 1, 0, 0xFFFFF, 0x9A, 0xCF);

    /* index 2: kernel data DPL 0, writable */
    gdt_set_entry(gdt, 2, 0, 0xFFFFF, 0x92, 0xCF);

    /* index 3: user code DPL 3, executable, readable */
    gdt_set_entry(gdt, 3, 0, 0xFFFFF, 0xFA, 0xCF);

    /* index 4: user data DPL 3, writable */
    gdt_set_entry(gdt, 4, 0, 0xFFFFF, 0xF2, 0xCF);

    /* index 5: TSS */
    tss_install(core, 5);

    /* index 7: user thread-local storage in GS (gdt_set_tls) */
    gdt_set_entry(gdt, 7, 0, 0xFFFFF, 0xF2, 0xCF);

    /* index 8: the per-CPU data in FS (gdt_set_percpu) */
    gdt_set_entry(gdt, 8, 0, 0xFFFFF, 0x92, 0xCF);

    // the CPU reads only the GDTR from gp, so it can be on the stack
    gdt_flush((uint32_t)(uintptr_t)&gp);
    tss_flush();
}

void gdt_set_tls(uint32_t base)
{
    // a new base takes effect when GS is loaded again; the kernel does not
    // use GS, so the user's stays loaded with this selector
    gdt_set_entry(gdts[cpu_current()->index], 7, base, 0xFFFFF, 0xF2, 0xCF);
    __asm__ volatile("mov %0, %%gs" : : "r"((uint16_t)GDT_USER_TLS) : "memory");
}

void gdt_set_percpu(uint32_t core, uint32_t base)
{
    gdt_set_entry(gdts[core], 8, base, 0xFFFFF, 0x92, 0xCF);
    __asm__ volatile("mov %0, %%fs" : : "r"((uint16_t)GDT_KERNEL_PERCPU) : "memory");
}

void tss_set_kernel_stack(uintptr_t esp0)
{
    tsses[cpu_current()->index].esp0 = (uint32_t)esp0;
}

void tss_install_double_fault(uint32_t core, void (*entry)(void), uintptr_t stack_top)
{
    struct tss_entry *task = &double_fault_tsses[core];
    memset(task, 0, sizeof(*task));

    task->eip = (uint32_t)(uintptr_t)entry;
    task->esp = (uint32_t)stack_top;
    task->ebp = 0; // ends the backtrace frame chain
    task->eflags = 0x2; // reserved bit 1 set, interrupts off
    task->cs = GDT_KERNEL_CODE;
    task->ss = GDT_KERNEL_DATA;
    task->ds = GDT_KERNEL_DATA;
    task->es = GDT_KERNEL_DATA;
    task->fs = GDT_KERNEL_PERCPU;
    task->gs = GDT_KERNEL_DATA;
    task->iomap_base = sizeof(*task);

    // available 32-bit TSS, DPL 0. the GDT limit already covers index 6.
    gdt_set_entry(gdts[core], 6, (uint32_t)(uintptr_t)task, sizeof(*task) - 1, 0x89, 0x00);
}

void tss_set_double_fault_cr3(uint32_t core, uint32_t cr3)
{
    double_fault_tsses[core].cr3 = cr3;
}

void tss_interrupted_state(uint32_t *eip, uint32_t *esp, uint32_t *ebp)
{
    // the double-fault task loads FS from the GDT of its core, so
    // cpu_current() gives the core whose main TSS holds the state
    const struct tss_entry *tss = &tsses[cpu_current()->index];
    *eip = tss->eip;
    *esp = tss->esp;
    *ebp = tss->ebp;
}

#endif // !__x86_64__
