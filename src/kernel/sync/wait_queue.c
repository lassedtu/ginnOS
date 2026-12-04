#include "kernel/sync/wait_queue.h"
#include "kernel/scheduler/scheduler.h"
#include "arch/arch.h"
#include "kernel/assert.h"
#include "kernel/cpu/cpu.h"
#include "kernel/signal/signal.h"

/*
 * the list of each wait queue is guarded by sched_lock (scheduler.h), the
 * same lock as the ready queue, so a process moves from one to the other
 * in one step and no core sees it in neither.
 */

/**
 * append a process to the tail of the queue. the list is singly-linked
 * and short (usually one waiter), so an O(n) tail walk is fine and avoids
 * carrying a tail pointer. the caller holds sched_lock.
 */
static void queue_append(wait_queue_t *wq, process_t *proc)
{
    proc->wait_next = NULL;

    if (!wq->head)
    {
        wq->head = proc;
        return;
    }

    process_t *node = wq->head;
    while (node->wait_next)
    {
        node = node->wait_next;
    }
    node->wait_next = proc;
}

void wait_queue_init(wait_queue_t *wq)
{
    wq->head = NULL;
}

void wait_queue_sleep_locked(wait_queue_t *wq, bool interruptible)
{
    KASSERT(spin_is_held(&sched_lock), "wait_queue_sleep_locked without sched_lock");

    // without a running scheduler the switch below returns at once, and the
    // caller's retry would queue this process a second time
    KASSERT(scheduler_is_active(), "wait queue: blocking before the scheduler runs");

    process_t *proc = process_current();

    // a sender sets the signal pending, then takes sched_lock to wake the
    // process: one that is already pending is seen here, a later one finds
    // the process on the queue
    if (interruptible && signal_pending(proc))
    {
        return;
    }

    proc->state = PROC_STATE_BLOCKED;
    proc->waiting_on = wq;
    proc->interruptible = interruptible;
    scheduler_remove_locked(proc);
    queue_append(wq, proc);
    cpu_current()->ticks_remaining = 0;

    // the switch runs the next process; when this one is woken and
    // scheduled again, it continues here
    schedule_locked();
}

/**
 * sleep on a queue, with the caller's lock (or NULL) released while
 * asleep and taken again on return. with a word, the process does not
 * sleep if the word no longer has the value seen.
 */
static void block_full(wait_queue_t *wq, spinlock_t *lock, const volatile uint32_t *word,
                       uint32_t seen, bool interruptible)
{
    if (!process_current())
    {
        return;
    }

    // the process is on the queue before the caller's lock is free: a
    // waker must take that lock to change the condition, then sched_lock
    // to wake, so it finds this process queued
    uint32_t flags = arch_irq_save();
    spin_lock(&sched_lock);
    if (word && *word != seen)
    {
        spin_unlock(&sched_lock);
        arch_irq_restore(flags);
        return;
    }
    if (lock)
    {
        spin_unlock(lock);
    }
    wait_queue_sleep_locked(wq, interruptible);
    spin_unlock(&sched_lock);
    process_reap_orphans();

    // taken after sched_lock is free: sched_lock is the innermost lock
    if (lock)
    {
        spin_lock(lock);
    }
    arch_irq_restore(flags);
}

static void block(wait_queue_t *wq, spinlock_t *lock, bool interruptible)
{
    block_full(wq, lock, NULL, 0, interruptible);
}

void wait_queue_block(wait_queue_t *wq)
{
    block(wq, NULL, false);
}

void wait_queue_block_interruptible(wait_queue_t *wq)
{
    block(wq, NULL, true);
}

void wait_queue_wait_word(wait_queue_t *wq, const volatile uint32_t *word, uint32_t seen)
{
    block_full(wq, NULL, word, seen, true);
}

/**
 * block() for a caller that holds a spinlock with interrupts masked.
 */
static void block_locked(wait_queue_t *wq, spinlock_t *lock, bool interruptible)
{
    KASSERT(!arch_irqs_enabled(), "wait_queue_block_locked: interrupts enabled");
    KASSERT(spin_is_held(lock), "wait_queue_block_locked: lock not held");
    block(wq, lock, interruptible);
}

void wait_queue_block_locked(wait_queue_t *wq, spinlock_t *lock)
{
    block_locked(wq, lock, false);
}

void wait_queue_block_locked_interruptible(wait_queue_t *wq, spinlock_t *lock)
{
    block_locked(wq, lock, true);
}

bool wait_queue_interrupt(process_t *proc)
{
    uint32_t flags = spin_lock_irqsave(&sched_lock);

    wait_queue_t *wq = proc->waiting_on;
    if (proc->state != PROC_STATE_BLOCKED || !wq || !proc->interruptible)
    {
        scheduler_unlock(flags);
        return false;
    }

    process_t **link = &wq->head;
    while (*link && *link != proc)
    {
        link = &(*link)->wait_next;
    }
    if (*link)
    {
        *link = proc->wait_next;
    }
    proc->wait_next = NULL;
    proc->waiting_on = NULL;
    scheduler_ready_locked(proc);
    scheduler_unlock(flags);
    return true;
}

void wait_queue_wake_one(wait_queue_t *wq)
{
    uint32_t flags = spin_lock_irqsave(&sched_lock);

    process_t *proc = wq->head;
    if (proc)
    {
        wq->head = proc->wait_next;
        proc->wait_next = NULL;
        proc->waiting_on = NULL;
        scheduler_ready_locked(proc);
    }

    scheduler_unlock(flags);
}

void wait_queue_wake_all_locked(wait_queue_t *wq)
{
    KASSERT(spin_is_held(&sched_lock), "wait_queue_wake_all_locked without sched_lock");

    process_t *proc = wq->head;
    while (proc)
    {
        process_t *next = proc->wait_next;
        proc->wait_next = NULL;
        proc->waiting_on = NULL;
        scheduler_ready_locked(proc);
        proc = next;
    }
    wq->head = NULL;
}

void wait_queue_wake_all(wait_queue_t *wq)
{
    uint32_t flags = spin_lock_irqsave(&sched_lock);
    wait_queue_wake_all_locked(wq);
    scheduler_unlock(flags);
}
