#include "scheduler.h"
#include "kernel/process/process.h"
#include "arch/arch.h"
#include "arch/arch_context.h"
#include "arch/x86/cpu/gdt.h"
#include "common/memory.h"
#include "kernel/assert.h"
#include "kernel/cpu/cpu.h"
#include "kernel/memory/user_space.h"

/*
 * locking: sched_lock guards the ready queue, the state of each process
 * and the list of each wait queue. it is the innermost lock: code that
 * holds it takes no other lock.
 *
 * the context switch happens with sched_lock held, and the process that
 * runs next releases it, as in Linux's finish_task_switch: a process that
 * was switched out returns from schedule_locked() to its caller, which
 * releases it; a new process releases it in scheduler_tail(). so no other
 * core can take a process from the queue while its registers are still
 * being saved. each caller restores its own interrupt state after the
 * release, because the context switch does not carry EFLAGS.
 */

spinlock_t sched_lock;

// doubly-linked intrusive ready queue (head and tail).
static process_t *queue_head;
static process_t *queue_tail;
static uint32_t queue_count;

// flag: scheduler is active (set after first process is scheduled).
static int scheduler_active;

// idle process: runs when no other process is ready.
static process_t idle_proc;
static uint8_t idle_stack[KERNEL_STACK_SIZE] __attribute__((aligned(4)));

/**
 * idle loop: halts the CPU until the next interrupt.
 * runs as a regular scheduled process with the lowest implicit priority
 * (it's only selected when the ready queue is empty).
 */
static void idle_entry(void)
{
    scheduler_tail();
    for (;;)
    {
        // the test and the halt with interrupts off: the interrupt of a
        // wakeup after the test ends the halt. reading queue_head without
        // the lock is only a hint; schedule_locked() reads it again
        arch_disable_interrupts();
        if (queue_head)
        {
            arch_enable_interrupts();
            scheduler_yield();
        }
        else
        {
            arch_safe_halt();
        }
    }
}

/**
 * append a process to the tail of the ready queue.
 */
static void queue_push(process_t *proc)
{
    proc->ready_next = NULL;
    proc->ready_prev = queue_tail;

    if (queue_tail)
    {
        queue_tail->ready_next = proc;
    }
    else
    {
        queue_head = proc;
    }

    queue_tail = proc;
    queue_count++;
}

/**
 * remove and return the process at the head of the ready queue.
 * @return process pointer, or NULL if queue is empty.
 */
static process_t *queue_pop(void)
{
    if (!queue_head)
    {
        return NULL;
    }

    process_t *proc = queue_head;
    queue_head = proc->ready_next;

    if (queue_head)
    {
        queue_head->ready_prev = NULL;
    }
    else
    {
        queue_tail = NULL;
    }

    proc->ready_next = NULL;
    proc->ready_prev = NULL;
    queue_count--;
    return proc;
}

/**
 * remove a specific process from anywhere in the ready queue.
 * O(1) since we have prev/next pointers.
 */
static void queue_remove(process_t *proc)
{
    if (proc->ready_prev)
    {
        proc->ready_prev->ready_next = proc->ready_next;
    }
    else
    {
        queue_head = proc->ready_next;
    }

    if (proc->ready_next)
    {
        proc->ready_next->ready_prev = proc->ready_prev;
    }
    else
    {
        queue_tail = proc->ready_prev;
    }

    proc->ready_next = NULL;
    proc->ready_prev = NULL;
    queue_count--;
}

/**
 * check whether a process is currently in the ready queue.
 */
static bool queue_contains(process_t *proc)
{
    return proc == queue_head || proc->ready_prev != NULL || proc->ready_next != NULL;
}

void scheduler_init(void)
{
    spinlock_init(&sched_lock);
    queue_head = NULL;
    queue_tail = NULL;
    queue_count = 0;
    cpu_current()->ticks_remaining = SCHED_TIME_SLICE;
    scheduler_active = 0;

    // set up the idle process (never goes through process_create)
    memset(&idle_proc, 0, sizeof(idle_proc));
    idle_proc.pid = 0;
    idle_proc.state = PROC_STATE_READY;
    idle_proc.kernel_stack = (uintptr_t)idle_stack;
    idle_proc.kernel_esp = (uintptr_t)idle_stack + KERNEL_STACK_SIZE;
    arch_fpu_clean(idle_proc.fpu_state);

    // prime the idle stack so the first switch into it runs idle_entry.
    arch_setup_initial_stack(&idle_proc, idle_entry);
}

void scheduler_ready_locked(process_t *proc)
{
    KASSERT(spin_is_held(&sched_lock), "scheduler_ready_locked without sched_lock");

    proc->state = PROC_STATE_READY;
    queue_push(proc);
    scheduler_active = 1;
}

void scheduler_remove_locked(process_t *proc)
{
    KASSERT(spin_is_held(&sched_lock), "scheduler_remove_locked without sched_lock");

    if (queue_contains(proc))
    {
        queue_remove(proc);
    }
}

void scheduler_ready(process_t *proc)
{
    if (!proc)
    {
        return;
    }

    uint32_t flags = spin_lock_irqsave(&sched_lock);
    scheduler_ready_locked(proc);
    scheduler_unlock(flags);
}

void scheduler_remove(process_t *proc)
{
    if (!proc)
    {
        return;
    }

    uint32_t flags = spin_lock_irqsave(&sched_lock);
    scheduler_remove_locked(proc);
    scheduler_unlock(flags);
}

void scheduler_unlock(uint32_t flags)
{
    spin_unlock(&sched_lock);
    arch_irq_restore(flags);
}

void scheduler_finish(uint32_t flags)
{
    spin_unlock(&sched_lock);

    // an orphan that exited on the stack this core just left can be freed
    // now; this is outside sched_lock, because freeing takes other locks
    process_reap_orphans();
    arch_irq_restore(flags);
}

/**
 * the end of a context switch, in the process that runs next: the process
 * that this core left is off its stack now, so another core can run it or
 * free it (process_destroy waits for on_cpu).
 */
static void finish_switch(void)
{
    cpu_t *cpu = cpu_current();
    process_t *prev = cpu->switch_prev;
    cpu->switch_prev = NULL;
    if (prev)
    {
        __atomic_store_n(&prev->on_cpu, false, __ATOMIC_RELEASE);
    }
}

void scheduler_tail(void)
{
    finish_switch();
    spin_unlock(&sched_lock);
    process_reap_orphans();
}

/**
 * the ticks a process runs before the next one: SCHED_TIME_SLICE at nice
 * 0, up to twice that at -20, and one tick from nice 1 on.
 */
static uint32_t slice_for(const process_t *proc)
{
    int32_t ticks = (20 - proc->nice) * (int32_t)SCHED_TIME_SLICE / 20;
    return ticks < 1 ? 1u : (uint32_t)ticks;
}

void schedule_locked(void)
{
    KASSERT(!arch_irqs_enabled(), "schedule_locked() with interrupts enabled");
    KASSERT(spin_is_held(&sched_lock), "schedule_locked() without sched_lock");

    process_t *current = process_current();
    process_t *next = queue_pop();

    if (!next)
    {
        if (current && current != &idle_proc && current->state == PROC_STATE_RUNNING)
        {
            // current is the only runnable process, keep it running
            cpu_current()->ticks_remaining = slice_for(current);
            return;
        }

        // nothing runnable, switch to idle
        next = &idle_proc;
    }

    if (current && current != &idle_proc && current->state == PROC_STATE_RUNNING)
    {
        // current process is still runnable, put it back in the queue
        current->state = PROC_STATE_READY;
        queue_push(current);
    }

    if (next == current)
    {
        // popped ourselves, no actual switch needed
        next->state = PROC_STATE_RUNNING;
        cpu_current()->ticks_remaining = slice_for(next);
        return;
    }

    // switch to the next process
    next->state = PROC_STATE_RUNNING;
    next->on_cpu = true;
    cpu_current()->switch_prev = current;
    process_set_current(next);

    // update TSS kernel stack to the new process's kernel stack top
    tss_set_kernel_stack(next->kernel_stack + KERNEL_STACK_SIZE);

    // switch to the new process's address space. the idle process and an
    // exiting process that already released its own have none: use the
    // kernel's, never a space some other process may free meanwhile.
    user_space_activate(next->space);
    arch_set_tls(next->tls);

    // reset time slice
    cpu_current()->ticks_remaining = slice_for(next);

    // the FPU/SSE registers follow the process: the kernel does not use
    // them, so the outgoing program's are still in the CPU here
    if (current)
    {
        arch_fpu_save(current->fpu_state);
    }
    arch_fpu_restore(next->fpu_state);

    // perform the context switch. this process continues here when it is
    // switched back, with sched_lock held by the core that did it
    if (current)
    {
        arch_context_switch(&current->kernel_esp, next->kernel_esp);
    }
    else
    {
        // no previous context to save (first schedule call)
        uintptr_t dummy_esp;
        arch_context_switch(&dummy_esp, next->kernel_esp);
    }
    finish_switch();
}

bool scheduler_is_active(void)
{
    return scheduler_active != 0;
}

void scheduler_tick(void)
{
    if (!scheduler_active)
    {
        return;
    }

    // the timer interrupt runs with interrupts masked
    spin_lock(&sched_lock);
    cpu_t *cpu = cpu_current();
    if (cpu->ticks_remaining > 0)
    {
        cpu->ticks_remaining--;
    }

    if (cpu->ticks_remaining == 0)
    {
        schedule_locked();
    }
    spin_unlock(&sched_lock);
    process_reap_orphans();
}

void scheduler_yield(void)
{
    if (!scheduler_active)
    {
        return;
    }

    uint32_t flags = spin_lock_irqsave(&sched_lock);
    cpu_current()->ticks_remaining = 0;
    schedule_locked();
    scheduler_finish(flags);
}
