#pragma once

/**
 * @file cpu.h
 * @brief the data of each core (per-CPU data). each core has a cpu_t,
 *        and a segment base points at it (arch/arch_cpu.h), so
 *        cpu_current() is one load. the state that belongs to "the core
 *        that runs this code", not to a process, is here.
 *
 * ginnOS starts only the boot core now; the other cores come with the SMP
 * work (plans: smp-plan.md).
 */

#include "arch/arch_cpu.h"
#include "common/stdint.h"

/** the most cores that ginnOS uses */
#define CPU_MAX 64

struct process;

/** the data of one core */
typedef struct cpu
{
    struct cpu *self;         // CPU_SELF: points at this cpu_t (arch_cpu_self reads it)
    uintptr_t kernel_sp;      // CPU_KERNEL_SP: the kernel stack of the syscall entry (x86_64)
    uintptr_t user_sp;        // CPU_USER_SP: the user stack while the syscall entry runs
    uint32_t index;           // 0 for the boot core
    struct process *current;  // the process that runs on this core
    uint32_t ticks_remaining; // timer ticks before the scheduler switches
} cpu_t;

/** the offsets that the assembly uses (asm64/syscall.asm); cpu.c checks them */
#define CPU_SELF      0
#define CPU_KERNEL_SP (1 * (int)sizeof(uintptr_t))
#define CPU_USER_SP   (2 * (int)sizeof(uintptr_t))

/** the data of all cores; index 0 is the boot core */
extern cpu_t cpus[CPU_MAX];

/** true once cpu_init_boot() has run, so cpu_current() is valid */
extern bool cpu_ready;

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
