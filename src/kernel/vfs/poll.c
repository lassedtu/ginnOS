#include "poll.h"

#include "kernel/time/timer.h"

static timed_queue_t poll_queue;

// changes on every poll_notify; a poller that saw a value sleeps only
// while it stays the same
static volatile uint32_t poll_events;

void poll_init(void)
{
    timed_queue_init(&poll_queue);
}

void poll_notify(void)
{
    __atomic_fetch_add(&poll_events, 1, __ATOMIC_SEQ_CST);
    timed_queue_wake_all(&poll_queue);
}

uint32_t poll_snapshot(void)
{
    return __atomic_load_n(&poll_events, __ATOMIC_SEQ_CST);
}

void poll_wait(uint64_t deadline, uint32_t seen)
{
    timed_queue_wait_word(&poll_queue, deadline, &poll_events, seen);
}
