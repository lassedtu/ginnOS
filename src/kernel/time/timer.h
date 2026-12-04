#pragma once

/**
 * kernel timing: the tick count and wait queues with a deadline.
 *
 * the PIT interrupts TIMER_HZ times a second; each interrupt is one tick.
 * a timed queue is a wait queue that a waiter can also leave when a given
 * tick arrives. the timer interrupt wakes every waiter of a queue when the
 * earliest deadline on it has passed; the waiters then check their own
 * deadline and condition, and sleep again if they still have to wait.
 */

#include "common/stdint.h"
#include "drivers/pit/pit.h"
#include "kernel/sync/wait_queue.h"

#define TIMER_HZ PIT_FREQUENCY_HZ

// a deadline that never comes
#define TIMER_NEVER UINT64_MAX

/**
 * a wait queue with a deadline.
 */
typedef struct timed_queue
{
    wait_queue_t waiters;
    volatile uint64_t deadline;   // earliest deadline of a waiter (TIMER_NEVER: none)
    struct timed_queue *next;     // the list timer_tick walks
} timed_queue_t;

/**
 * set up a queue and add it to the ones timer_tick checks. call once per
 * queue (queues live as long as the kernel).
 * @param queue the queue.
 */
void timed_queue_init(timed_queue_t *queue);

/**
 * sleep on a queue until it is woken or the deadline tick has come. for a
 * wait on time only: a wake between the caller's check and the sleep is
 * lost. the caller re-checks the deadline after waking.
 * @param queue the queue.
 * @param deadline the tick to wake at, or TIMER_NEVER.
 */
void timed_queue_block(timed_queue_t *queue, uint64_t deadline);

/**
 * like timed_queue_block, but a signal for the process also wakes it.
 */
void timed_queue_block_interruptible(timed_queue_t *queue, uint64_t deadline);

/**
 * sleep on a queue until it is woken or the deadline tick has come, with
 * a spinlock released while asleep and held again on return. the caller
 * tests its condition with the lock held, and the waker takes the lock to
 * change it, so a wake between the test and the sleep is not lost.
 * @param queue the queue.
 * @param deadline the tick to wake at, or TIMER_NEVER.
 * @param lock a lock taken with spin_lock_irqsave() by the caller.
 */
void timed_queue_block_locked(timed_queue_t *queue, uint64_t deadline, spinlock_t *lock);

/**
 * like timed_queue_block_locked, but a signal for the process also wakes
 * it.
 */
void timed_queue_block_locked_interruptible(timed_queue_t *queue, uint64_t deadline,
                                            spinlock_t *lock);

/**
 * sleep on a queue while a counter has the value the caller saw, until it
 * is woken, the deadline tick comes or a signal arrives. a waker changes
 * the counter, then wakes the queue: a change before the sleep is seen, a
 * later one finds the process asleep. for waits on many things at once
 * (poll), where no one lock guards the condition.
 * @param queue the queue.
 * @param deadline the tick to wake at, or TIMER_NEVER.
 * @param word the counter.
 * @param seen the value the caller read before it tested its condition.
 */
void timed_queue_wait_word(timed_queue_t *queue, uint64_t deadline, const volatile uint32_t *word,
                           uint32_t seen);

/**
 * wake every waiter of a queue (they re-check their condition).
 * @param queue the queue.
 */
void timed_queue_wake_all(timed_queue_t *queue);

/**
 * called from the timer interrupt on every tick: wake the queues whose
 * earliest deadline has passed.
 * @param now the current tick.
 */
void timer_tick(uint64_t now);

#define TIMER_POLL_HOOKS 6

/** a function the timer interrupt calls on every tick (now: the tick count). */
typedef void (*timer_poll_fn)(uint64_t now);

/**
 * call fn on every tick, in the timer interrupt (interrupts off). for
 * drivers that poll their device, such as the USB keyboard. there is room
 * for TIMER_POLL_HOOKS functions; more are ignored.
 */
void timer_add_poll_hook(timer_poll_fn fn);

/**
 * the current tick.
 */
uint64_t timer_now(void);

/**
 * the number of ticks that covers at least a time span (rounded up).
 * @param ms milliseconds.
 * @return ticks.
 */
uint64_t timer_ms_to_ticks(uint32_t ms);
