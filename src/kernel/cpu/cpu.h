#pragma once

/**
 * @file cpu.h
 * @brief the data of each core (per-CPU data). each core has a cpu_t,
 *        and a segment base points at it (arch/arch_cpu.h), so
 *        cpu_current() is one load. the state that belongs to "the core
 *        that runs this code", not to a process, is here.
 *
 * the boot core starts the other cores (smp.c). they wait in their idle
 * loop and do not run processes yet.
 */

#include "arch/arch_cpu.h"
#include "common/stdint.h"

/** the most cores that ginnOS uses */
#define CPU_MAX 64

struct process;
struct user_space;

/** the data of one core */
typedef struct cpu
{
    struct cpu *self;         // CPU_SELF: points at this cpu_t (arch_cpu_self reads it)
    uintptr_t kernel_sp;      // CPU_KERNEL_SP: the kernel stack of the syscall entry (x86_64)
    uintptr_t user_sp;        // CPU_USER_SP: the user stack while the syscall entry runs
    uint32_t index;           // 0 for the boot core
    struct process *current;  // the process that runs on this core
    struct process *switch_prev; // the process this core switches away from, until the switch ends
    uint32_t ticks_remaining; // timer ticks before the scheduler switches
    uint32_t apic_id;         // the local APIC id of the core
    uintptr_t idle_stack;     // the bottom of the stack the core starts on (0: boot core)
    volatile bool online;     // set by the core when it has started
    struct user_space *active_space;  // the user space whose page tables are loaded, or NULL
    volatile bool tlb_flush_pending;  // another core asks for a TLB flush (tlb.c)
    uint32_t tlb_flushes;             // the flushes done for other cores
} cpu_t;

/** the offsets that the assembly uses (asm64/syscall.asm); cpu.c checks them */
#define CPU_SELF      0
#define CPU_KERNEL_SP (1 * (int)sizeof(uintptr_t))
#define CPU_USER_SP   (2 * (int)sizeof(uintptr_t))

/** the data of all cores; index 0 is the boot core */
extern cpu_t cpus[CPU_MAX];

/** true once cpu_init_boot() has run, so cpu_current() is valid */
extern bool cpu_ready;

/** the number of cores that run: cpus[0] to cpus[cpu_count - 1] */
extern uint32_t cpu_count;

/**
 * set up the cpu_t of the boot core and point the per-CPU segment at it.
 * call it once, right after the GDT is loaded, before anything uses
 * cpu_current().
 */
void cpu_init_boot(void);

/** the data of the core that runs the call */
static inline cpu_t *cpu_current(void)
{
    return arch_cpu_self();
}

/**
 * start the other cores that the ACPI MADT gives, one at a time. the
 * kernel command line can limit them: "nosmp" keeps only the boot core,
 * "maxcpus=N" starts at most N cores, the boot core included. call it on
 * the boot core with interrupts on, after apic_init.
 */
void smp_init(void);

/**
 * the rest of the start of a core other than the boot core, after the
 * arch code has set up its registers, tables and local APIC. it marks the
 * core online and waits in an idle loop with interrupts on.
 * @param cpu the cpu_t of the core that runs the call.
 */
void cpu_ap_main(cpu_t *cpu) __attribute__((noreturn));
