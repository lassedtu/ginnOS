#include "scheduler.h"
#include "kernel/process/process.h"
#include "arch/arch.h"
#include "arch/arch_context.h"
#include "arch/x86/cpu/gdt.h"
#include "common/memory.h"
#include "kernel/assert.h"
#include "kernel/cpu/cpu.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/user_space.h"
#include "kernel/panic.h"

/*
 * each core has a run queue in its cpu_t and an idle task. a process that
 * becomes ready goes to the queue of one core (select_core), and the core
 * runs the processes of its queue in turn. one lock for all queues keeps
 * a wakeup and a move between cores simple; Linux has a lock in each run
 * queue, which can come later if the lock is contended.
 *
 * locking: sched_lock guards the run queues, the state of each process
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
 *
 * load balancing (a small form of Linux's balance between run queues): a
 * core whose queue is empty when it schedules takes a process from the
 * core with the most load. a busy core checks the balance each
 * BALANCE_INTERVAL ticks, and takes a process if another core has at
 * least two more. while sched_lock is held, no process in a queue is on
 * a core (the switch away from it ends before the lock is released), so
 * a process can move between queues at any time under the lock.
 */

spinlock_t sched_lock;

// the ticks between two checks of the balance on a busy core (100 ms)
#define BALANCE_INTERVAL 10

// flag: scheduler is active (set after first process is scheduled).
static int scheduler_active;

/**
 * the idle loop of a core: halt until an interrupt, and run a process when
 * one is in the queue of the core.
 */
static void __attribute__((noreturn)) idle_loop(void)
{
    // the idle task never moves to another core
    const cpu_t *cpu = cpu_current();
    for (;;)
    {
        // the test and the halt with interrupts off: the interrupt of a
        // wakeup after the test ends the halt. reading run_head without the
        // lock is only a hint; schedule_locked() reads it again
        arch_disable_interrupts();
        if (cpu->run_head)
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
 * the first code of the idle task of the boot core.
 */
static void idle_entry(void)
{
    scheduler_tail();
    idle_loop();
}

/**
 * append a process to the tail of the run queue of a core.
 */
static void queue_push(cpu_t *cpu, process_t *proc)
{
    proc->cpu = cpu->index;
    proc->ready_next = NULL;
    proc->ready_prev = cpu->run_tail;

    if (cpu->run_tail)
    {
        cpu->run_tail->ready_next = proc;
    }
    else
    {
        cpu->run_head = proc;
    }

    cpu->run_tail = proc;
    cpu->run_count++;
}

/**
 * remove and return the process at the head of the run queue of a core.
 * @return process pointer, or NULL if queue is empty.
 */
static process_t *queue_pop(cpu_t *cpu)
{
    process_t *proc = cpu->run_head;
    if (!proc)
    {
        return NULL;
    }

    cpu->run_head = proc->ready_next;
    if (cpu->run_head)
    {
        cpu->run_head->ready_prev = NULL;
    }
    else
    {
        cpu->run_tail = NULL;
    }

    proc->ready_next = NULL;
    proc->ready_prev = NULL;
    cpu->run_count--;
    return proc;
}

/**
 * remove a process from the run queue it is on (the queue of proc->cpu).
 */
static void queue_remove(process_t *proc)
{
    cpu_t *cpu = &cpus[proc->cpu];
    if (proc->ready_prev)
    {
        proc->ready_prev->ready_next = proc->ready_next;
    }
    else
    {
        cpu->run_head = proc->ready_next;
    }

    if (proc->ready_next)
    {
        proc->ready_next->ready_prev = proc->ready_prev;
    }
    else
    {
        cpu->run_tail = proc->ready_prev;
    }

    proc->ready_next = NULL;
    proc->ready_prev = NULL;
    cpu->run_count--;
}

/**
 * check whether a process is in a run queue.
 */
static bool queue_contains(const process_t *proc)
{
    return proc == cpus[proc->cpu].run_head || proc->ready_prev != NULL ||
           proc->ready_next != NULL;
}

/**
 * true if the core runs its idle task and has nothing in its queue.
 */
static bool core_is_idle(const cpu_t *cpu)
{
    return cpu->current == cpu->idle && cpu->run_count == 0;
}

/**
 * the processes that the core runs or has in its queue.
 */
static uint32_t core_load(const cpu_t *cpu)
{
    return cpu->run_count + (cpu->current != cpu->idle ? 1u : 0u);
}

/**
 * the core whose queue gets a process that becomes ready. a process that
 * ran before stays on its last core if that core is idle, because the
 * cache of the core can still hold its data. else an idle core gets it.
 * with no idle core, a process that ran before stays on its last core, and
 * a new process goes to the core with the least load.
 */
static cpu_t *select_core(const process_t *proc)
{
    bool ran_before = proc->state != PROC_STATE_NEW;
    cpu_t *last = &cpus[proc->cpu];
    if (ran_before && last->idle && core_is_idle(last))
    {
        return last;
    }

    cpu_t *least = NULL;
    for (uint32_t i = 0; i < cpu_count; i++)
    {
        cpu_t *cpu = &cpus[i];
        if (!cpu->idle)
        {
            continue; // the core does not run processes yet
        }
        if (core_is_idle(cpu))
        {
            return cpu;
        }
        if (!least || core_load(cpu) < core_load(least))
        {
            least = cpu;
        }
    }
    if (ran_before && last->idle)
    {
        return last;
    }
    return least ? least : cpu_current();
}

/**
 * the core other than self with the most load that has a process in its
 * queue, or NULL if there is none.
 */
static cpu_t *busiest_core(const cpu_t *self)
{
    cpu_t *busiest = NULL;
    for (uint32_t i = 0; i < cpu_count; i++)
    {
        cpu_t *cpu = &cpus[i];
        if (cpu == self || !cpu->idle || cpu->run_count == 0)
        {
            continue;
        }
        if (!busiest || core_load(cpu) > core_load(busiest))
        {
            busiest = cpu;
        }
    }
    return busiest;
}

process_t *scheduler_pull_locked(cpu_t *cpu, uint32_t min_load)
{
    KASSERT(spin_is_held(&sched_lock), "scheduler_pull_locked without sched_lock");

    cpu_t *busiest = busiest_core(cpu);
    if (!busiest || core_load(busiest) < min_load)
    {
        return NULL;
    }

    // the head of the queue waited the longest, so the cache of that core
    // is the least likely to still hold its data
    process_t *proc = busiest->run_head;
    queue_remove(proc);
    queue_push(cpu, proc);
    cpu->pulls++;
    return proc;
}

/**
 * allocate the idle task of a core. the idle task runs when the queue of
 * the core is empty; it is never in a queue, so it stays on its core. it
 * is never freed. it comes from the heap and not from static memory, so
 * that the i686 kernel image stays below 640 KiB.
 * @return the task, or NULL if there is no memory.
 */
static process_t *alloc_idle(void)
{
    // the heap gives 4-byte alignment, and fpu_state needs 16 (fxsave):
    // take 15 more bytes and round up
    void *raw = kmalloc(sizeof(process_t) + 15);
    if (!raw)
    {
        return NULL;
    }
    return (process_t *)(((uintptr_t)raw + 15) & ~(uintptr_t)15);
}

/**
 * set up the idle task of a core. call it with sched_lock held.
 */
static process_t *make_idle(cpu_t *cpu, process_t *idle, uintptr_t stack)
{
    memset(idle, 0, sizeof(*idle));
    idle->pid = 0;
    idle->state = PROC_STATE_READY;
    idle->cpu = cpu->index;
    idle->kernel_stack = stack;
    idle->kernel_esp = stack + KERNEL_STACK_SIZE;
    arch_fpu_clean(idle->fpu_state);
    cpu->ticks_remaining = SCHED_TIME_SLICE;
    cpu->idle = idle;
    return idle;
}

void scheduler_init(void)
{
    spinlock_init(&sched_lock);
    scheduler_active = 0;

    // the idle task of the boot core starts on a fresh stack at idle_entry;
    // the other cores use the stack they start on. the stack comes from the
    // heap, because kstack_alloc() has exactly one slot for each process
    process_t *idle = alloc_idle();
    void *raw = kmalloc(KERNEL_STACK_SIZE + 15);
    if (!idle || !raw)
    {
        kernel_panic("scheduler: no memory for the idle task");
    }
    uintptr_t stack = ((uintptr_t)raw + 15) & ~(uintptr_t)15;
    uint32_t flags = spin_lock_irqsave(&sched_lock);
    make_idle(cpu_current(), idle, stack);
    spin_unlock_irqrestore(&sched_lock, flags);
    arch_setup_initial_stack(idle, idle_entry);
}

bool scheduler_run_core(void)
{
    process_t *idle = alloc_idle();
    if (!idle)
    {
        return false;
    }

    // the code that starts the core becomes its idle task, on the stack
    // the core started on
    cpu_t *cpu = cpu_current();
    spin_lock(&sched_lock);
    make_idle(cpu, idle, cpu->idle_stack);
    idle->state = PROC_STATE_RUNNING;
    idle->on_cpu = true;
    process_set_current(idle);
    spin_unlock(&sched_lock);
    idle_loop();
}

void scheduler_ready_locked(process_t *proc)
{
    KASSERT(spin_is_held(&sched_lock), "scheduler_ready_locked without sched_lock");

    cpu_t *target = select_core(proc);
    bool was_idle = target->current == target->idle;
    proc->state = PROC_STATE_READY;
    queue_push(target, proc);
    scheduler_active = 1;

    // an idle core halts until an interrupt; a busy core takes the process
    // at its next tick
    if (target != cpu_current() && was_idle)
    {
        arch_cpu_send_ipi(target, ARCH_IPI_RESCHEDULE);
    }
}

void scheduler_remove_locked(process_t *proc)
{
    KASSERT(spin_is_held(&sched_lock), "scheduler_remove_locked without sched_lock");

    if (queue_contains(proc))
    {
        queue_remove(proc);
    }
}

void scheduler_kick(process_t *proc)
{
    uint32_t flags = spin_lock_irqsave(&sched_lock);
    if (proc->state == PROC_STATE_RUNNING && proc->cpu != cpu_current()->index)
    {
        arch_cpu_send_ipi(&cpus[proc->cpu], ARCH_IPI_RESCHEDULE);
    }
    scheduler_unlock(flags);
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

    cpu_t *cpu = cpu_current();
    process_t *current = cpu->current;
    bool keep = current && current != cpu->idle && current->state == PROC_STATE_RUNNING;
    process_t *next = queue_pop(cpu);
    if (!next && !keep && scheduler_pull_locked(cpu, 1))
    {
        // the core becomes idle: take a process that waits on another core
        next = queue_pop(cpu);
    }

    if (!next)
    {
        if (keep)
        {
            // current is the only runnable process, keep it running
            cpu->ticks_remaining = slice_for(current);
            return;
        }

        // nothing runnable, switch to idle
        next = cpu->idle;
    }

    if (keep)
    {
        // current process is still runnable, put it back in the queue
        current->state = PROC_STATE_READY;
        queue_push(cpu, current);
    }

    if (next == current)
    {
        // popped ourselves, no actual switch needed
        next->state = PROC_STATE_RUNNING;
        cpu->ticks_remaining = slice_for(next);
        return;
    }

    // switch to the next process
    next->state = PROC_STATE_RUNNING;
    next->on_cpu = true;
    cpu->switch_prev = current;
    process_set_current(next);

    // update TSS kernel stack to the new process's kernel stack top
    tss_set_kernel_stack(next->kernel_stack + KERNEL_STACK_SIZE);

    // switch to the new process's address space. the idle process and an
    // exiting process that already released its own have none: use the
    // kernel's, never a space some other process may free meanwhile.
    user_space_activate(next->space);
    arch_set_tls(next->tls);

    // reset time slice
    cpu->ticks_remaining = slice_for(next);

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

    if (++cpu->balance_ticks >= BALANCE_INTERVAL)
    {
        // an idle core pulls when it schedules; this is for a busy core
        cpu->balance_ticks = 0;
        if (cpu->current != cpu->idle)
        {
            scheduler_pull_locked(cpu, core_load(cpu) + 2);
        }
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
