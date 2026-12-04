#include "kernel/sync/spinlock.h"

#include "arch/arch.h"
#include "kernel/assert.h"
#include "kernel/cpu/cpu.h"
#include "kernel/panic.h"
#include "kernel/memory/tlb.h"

#ifndef NDEBUG
// about a second of spinning on a fast core: no lock is held that long, so
// the holder is stuck (a lock taken twice, or a holder that sleeps)
#define SPIN_LIMIT (1u << 28)
#endif

/**
 * the value for the holder field: the index + 1 of this core, so 0 can
 * mean "free". before cpu_init_boot() only the boot core runs.
 */
static uint32_t this_core(void)
{
    return cpu_ready ? cpu_current()->index + 1 : 1;
}

void spinlock_init(spinlock_t *lock)
{
    lock->next = 0;
    lock->owner = 0;
    lock->holder = 0;
}

void spin_lock(spinlock_t *lock)
{
    KASSERT(!arch_irqs_enabled(), "spin_lock with interrupts enabled");
    KASSERT(lock->holder != this_core(), "spin_lock on a lock this core holds");

    // lock xadd: each core gets its own ticket, in the order they ask
    uint32_t ticket = __atomic_fetch_add(&lock->next, 1, __ATOMIC_RELAXED);

#ifndef NDEBUG
    uint32_t spins = 0;
#endif
    while (__atomic_load_n(&lock->owner, __ATOMIC_ACQUIRE) != ticket)
    {
        // the holder may wait for this core to flush its TLB (tlb.h)
        tlb_poll();
        __asm__ volatile("pause");
#ifndef NDEBUG
        if (++spins == SPIN_LIMIT)
        {
            kernel_panic("spinlock: held too long");
        }
#endif
    }
    lock->holder = this_core();
}

void spin_unlock(spinlock_t *lock)
{
    KASSERT(lock->holder == this_core(), "spin_unlock on a lock this core does not hold");
    lock->holder = 0;

    // only the holder changes owner, so a plain add with a release store is
    // enough; the release makes the changes in the section visible first
    __atomic_store_n(&lock->owner, lock->owner + 1, __ATOMIC_RELEASE);
}

uint32_t spin_lock_irqsave(spinlock_t *lock)
{
    uint32_t flags = arch_irq_save();
    spin_lock(lock);
    return flags;
}

void spin_unlock_irqrestore(spinlock_t *lock, uint32_t flags)
{
    spin_unlock(lock);
    arch_irq_restore(flags);
}

bool spin_is_held(const spinlock_t *lock)
{
    return lock->holder == this_core();
}
