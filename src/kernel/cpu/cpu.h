#pragma once

/**
 * @file cpu.h
 * @brief the data of each core (per-CPU data). each core has a cpu_t,
 *        and a segment base points at it (arch/arch_cpu.h), so
 *        cpu_current() is one load. the state that belongs to "the core
 *        that runs this code", not to a process, is here.
 *
 * the boot core starts the other cores (smp.c). each core runs processes
 * from its own run queue (scheduler.c).
 */

#include "arch/arch_cpu.h"
#include "common/stdint.h"

/** the most cores that ginnOS uses */
#define CPU_MAX 64

struct process;
struct user_space;

/**
 * the timer ticks of a core since boot, as the "cpu" lines of Linux's
 * /proc/stat. only the core itself adds to them, in its timer interrupt.
 * another core that reads them on i686 can see a torn value when the low
 * half overflows (after 497 days), which is only for display.
 */
typedef struct
{
    uint64_t user;   // user code of a process with nice 0 or less
    uint64_t nice;   // user code of a process with nice 1 or more
    uint64_t system; // kernel code for a process
    uint64_t idle;   // the idle task
} cpu_times_t;

/** the data of one core */
typedef struct cpu
{
    struct cpu *self;         // CPU_SELF: points at this cpu_t (arch_cpu_self reads it)
    uintptr_t kernel_sp;      // CPU_KERNEL_SP: the kernel stack of the syscall entry (x86_64)
    uintptr_t user_sp;        // CPU_USER_SP: the user stack while the syscall entry runs
    uint32_t index;           // 0 for the boot core
    struct process *current;  // the process that runs on this core
    struct process *switch_prev; // the process this core switches away from, until the switch ends
    struct process *idle;     // the idle task, or NULL if the core runs no processes
    struct process *run_head; // the run queue of the core (sched_lock)
    struct process *run_tail;
    uint32_t run_count;
    uint32_t ticks_remaining; // timer ticks before the scheduler switches
    uint32_t balance_ticks;   // timer ticks since the last check of the balance
    uint32_t pulls;           // the processes this core took from other cores
    cpu_times_t times;        // the ticks of this core since boot (process_account_tick)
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
 * core online and becomes the idle task of the core, which runs processes
 * from the run queue of the core.
 * @param cpu the cpu_t of the core that runs the call.
 * @param has_timer true if the core has a timer. without one the
 *        scheduler cannot end a time slice on the core, so the core only
 *        halts and runs no processes.
 */
void cpu_ap_main(cpu_t *cpu, bool has_timer) __attribute__((noreturn));
