/**
 * @file tlb.c
 * @brief TLB shootdown (tlb.h).
 */

#include "kernel/memory/tlb.h"

#include "arch/arch.h"
#include "arch/arch_cpu.h"
#include "kernel/memory/user_space.h"
#include "kernel/panic.h"
#include "kernel/sync/spinlock.h"

// about one second of waiting at 1 GHz: a core that does not answer for so
// long has stopped with interrupts off (a debug build panics)
#define WAIT_LIMIT (1u << 28)

// one request at a time; its range and the cores that have not flushed
static spinlock_t flush_lock;
static volatile uintptr_t flush_start;
static volatile uintptr_t flush_end;
static volatile uint32_t flush_remaining;

void tlb_init(void)
{
    spinlock_init(&flush_lock);
}

/**
 * send the request to the other cores that can hold an entry of the
 * range: those with space loaded, or all for the kernel (space NULL).
 */
static void shootdown(const user_space_t *space, uintptr_t start, uintptr_t end)
{
    // the other cores start before any page table changes with them on
    if (cpu_count == 1)
    {
        return;
    }

    uint32_t flags = spin_lock_irqsave(&flush_lock);
    uint32_t self = cpu_current()->index;

    // a core that loads the space after this test loads it after the change
    // too, so it cannot hold an old entry
    uint32_t targets[CPU_MAX];
    uint32_t count = 0;
    for (uint32_t i = 0; i < cpu_count; i++)
    {
        if (i != self && cpus[i].online && (!space || user_space_on_cpu(space, i)))
        {
            targets[count++] = i;
        }
    }
    if (count == 0)
    {
        spin_unlock_irqrestore(&flush_lock, flags);
        return;
    }

    flush_start = start;
    flush_end = end;
    __atomic_store_n(&flush_remaining, count, __ATOMIC_RELEASE);
    for (uint32_t i = 0; i < count; i++)
    {
        __atomic_store_n(&cpus[targets[i]].tlb_flush_pending, true, __ATOMIC_RELEASE);
        arch_cpu_send_ipi(&cpus[targets[i]], ARCH_IPI_TLB_FLUSH);
    }

    for (uint32_t spin = 0; __atomic_load_n(&flush_remaining, __ATOMIC_ACQUIRE) != 0; spin++)
    {
#ifndef NDEBUG
        if (spin > WAIT_LIMIT)
        {
            kernel_panic("tlb: a core does not answer the flush");
        }
#else
        (void)spin;
#endif
        __asm__ volatile("pause");
    }
    spin_unlock_irqrestore(&flush_lock, flags);
}

void tlb_shootdown_user(user_space_t *space, uintptr_t start, uintptr_t end)
{
    if (space)
    {
        shootdown(space, start, end);
    }
}

void tlb_shootdown_kernel(uintptr_t start, uintptr_t end)
{
    shootdown(NULL, start, end);
}

void tlb_do_pending(void)
{
    cpu_t *cpu = cpu_current();
    if (!__atomic_load_n(&cpu->tlb_flush_pending, __ATOMIC_ACQUIRE))
    {
        return;
    }

    arch_tlb_flush_local(flush_start, flush_end);
    cpu->tlb_flushes++;
    __atomic_store_n(&cpu->tlb_flush_pending, false, __ATOMIC_RELAXED);
    __atomic_sub_fetch(&flush_remaining, 1, __ATOMIC_RELEASE);
}
