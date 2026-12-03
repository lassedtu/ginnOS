#pragma once

/**
 * @file arch_cpu.h
 * @brief the arch part of per-CPU data: a segment base that points at the
 *        cpu_t of the core (kernel/cpu/cpu.h). x86_64 uses the GS base,
 *        i686 a GDT entry in FS, as in Linux.
 */

struct cpu;

/**
 * point the per-CPU segment of the core that runs the call at its cpu_t.
 * the first field of a cpu_t must point at the cpu_t itself.
 * @param cpu the data of this core.
 */
void arch_cpu_set_base(struct cpu *cpu);

/**
 * the cpu_t of the core that runs the call: one load through the per-CPU
 * segment. volatile, because a thread can move to another core between
 * two calls.
 */
static inline struct cpu *arch_cpu_self(void)
{
    struct cpu *self;
#ifdef __x86_64__
    __asm__ volatile("mov %%gs:0, %0" : "=r"(self));
#else
    __asm__ volatile("mov %%fs:0, %0" : "=r"(self));
#endif
    return self;
}
