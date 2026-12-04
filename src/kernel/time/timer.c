#include "timer.h"

#include "arch/arch.h"
#include "kernel/assert.h"
#include "kernel/process/process.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/signal/signal.h"

// every timed queue. the list, and the deadline of each queue, are
// guarded by sched_lock, so the deadline is set in the same step as the
// waiter goes on the queue, and a tick cannot clear it in between
static timed_queue_t *queues;

void timed_queue_init(timed_queue_t *queue)
{
    wait_queue_init(&queue->waiters);
    queue->deadline = TIMER_NEVER;

    uint32_t flags = spin_lock_irqsave(&sched_lock);
    queue->next = queues;
    queues = queue;
    scheduler_unlock(flags);
}

/**
 * the common sleep of the timed queues.
 * @param lock the caller's lock, released while asleep, or NULL.
 * @param word with seen: do not sleep if *word is no longer seen, or NULL.
 */
static void sleep_on(timed_queue_t *queue, uint64_t deadline, spinlock_t *lock,
                     const volatile uint32_t *word, uint32_t seen, bool interruptible)
{
    if (!process_current())
    {
        return;
    }

    uint32_t flags = arch_irq_save();
    spin_lock(&sched_lock);
    if (word && *word != seen)
    {
        spin_unlock(&sched_lock);
        arch_irq_restore(flags);
        return;
    }

    if (deadline < queue->deadline)
    {
        queue->deadline = deadline;
    }
    if (lock)
    {
        spin_unlock(lock);
    }
    wait_queue_sleep_locked(&queue->waiters, interruptible);
    spin_unlock(&sched_lock);
    process_reap_orphans();

    if (lock)
    {
        spin_lock(lock);
    }
    arch_irq_restore(flags);
}

void timed_queue_block(timed_queue_t *queue, uint64_t deadline)
{
    sleep_on(queue, deadline, NULL, NULL, 0, false);
}

void timed_queue_block_interruptible(timed_queue_t *queue, uint64_t deadline)
{
    sleep_on(queue, deadline, NULL, NULL, 0, true);
}

void timed_queue_block_locked(timed_queue_t *queue, uint64_t deadline, spinlock_t *lock)
{
    KASSERT(spin_is_held(lock), "timed_queue_block_locked: lock not held");
    sleep_on(queue, deadline, lock, NULL, 0, false);
}

void timed_queue_block_locked_interruptible(timed_queue_t *queue, uint64_t deadline,
                                            spinlock_t *lock)
{
    KASSERT(spin_is_held(lock), "timed_queue_block_locked_interruptible: lock not held");
    sleep_on(queue, deadline, lock, NULL, 0, true);
}

void timed_queue_wait_word(timed_queue_t *queue, uint64_t deadline, const volatile uint32_t *word,
                           uint32_t seen)
{
    sleep_on(queue, deadline, NULL, word, seen, true);
}

void timed_queue_wake_all(timed_queue_t *queue)
{
    wait_queue_wake_all(&queue->waiters);
}

static timer_poll_fn poll_hooks[TIMER_POLL_HOOKS];

void timer_add_poll_hook(timer_poll_fn fn)
{
    for (int i = 0; i < TIMER_POLL_HOOKS; i++)
    {
        if (!poll_hooks[i])
        {
            poll_hooks[i] = fn;
            return;
        }
    }
}

void timer_tick(uint64_t now)
{
    signal_alarm_tick(now);

    for (int i = 0; i < TIMER_POLL_HOOKS && poll_hooks[i]; i++)
    {
        poll_hooks[i](now);
    }

    // the timer interrupt runs with interrupts masked
    spin_lock(&sched_lock);
    for (timed_queue_t *queue = queues; queue; queue = queue->next)
    {
        if (queue->deadline <= now)
        {
            // the waiters set the next earliest deadline as they sleep again
            queue->deadline = TIMER_NEVER;
            wait_queue_wake_all_locked(&queue->waiters);
        }
    }
    spin_unlock(&sched_lock);
}

uint64_t timer_now(void)
{
    return pit_get_ticks();
}

// a tick is a whole number of milliseconds, so the conversion needs no
// 64-bit division (which the freestanding kernel has no helper for)
_Static_assert(1000 % TIMER_HZ == 0, "TIMER_HZ must divide 1000");
#define MS_PER_TICK (1000 / TIMER_HZ)

uint64_t timer_ms_to_ticks(uint32_t ms)
{
    return ms / MS_PER_TICK + (ms % MS_PER_TICK != 0);
}
