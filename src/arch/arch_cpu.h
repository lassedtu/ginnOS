#pragma once

/**
 * @file arch_cpu.h
 * @brief the arch part of per-CPU data: a segment base that points at the
 *        cpu_t of the core (kernel/cpu/cpu.h). x86_64 uses the GS base,
 *        i686 a GDT entry in FS, as in Linux.
 */

#include "common/stddef.h"
#include "common/stdint.h"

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

/**
 * keep a page of low memory for the start code of the other cores. call it
 * right after pmm_init, before other allocations can take that memory.
 */
void arch_smp_reserve(void);

/**
 * get ready to start the other cores: copy the start code to its page and
 * make the page tables it uses. it also sets the hardware id of the boot
 * core in its cpu_t.
 * @param boot the cpu_t of the boot core.
 * @return false if the other cores cannot start (no local APIC, no low
 *         page or no memory).
 */
bool arch_smp_prepare(struct cpu *boot);

/**
 * start one core and wait up to 100 ms for it to say it is online.
 * @param cpu its cpu_t, with index, apic_id and idle_stack set.
 * @return true if the core runs.
 */
bool arch_cpu_start(struct cpu *cpu);

/**
 * release what only the start of the cores used.
 * @param all_started false if a core did not answer: then the start code
 *        and its page tables stay, because that core can still start late.
 */
void arch_smp_finish(bool all_started);

/** the size of the buffer for arch_cpu_model(), with the terminating 0 */
#define ARCH_CPU_MODEL_MAX 49

/**
 * the model name of the CPU, as the CPU gives it (the CPUID brand string
 * on x86), or "unknown".
 * @param buffer receives the name, terminated by 0.
 * @param size the size of buffer, at most ARCH_CPU_MODEL_MAX is used.
 */
void arch_cpu_model(char *buffer, size_t size);

/** the kinds of interrupts one core sends to another */
typedef enum
{
    ARCH_IPI_TLB_FLUSH, // do the TLB flush that tlb.c asks for
    ARCH_IPI_RESCHEDULE, // enter the kernel: a process is ready, or has a signal
    ARCH_IPI_STOP,       // halt for ever (a panic); it comes also when interrupts are off
} arch_ipi_t;

/**
 * send an interrupt to another core.
 * @param cpu the core; it must be online.
 * @param ipi what the core is to do.
 */
void arch_cpu_send_ipi(const struct cpu *cpu, arch_ipi_t ipi);
