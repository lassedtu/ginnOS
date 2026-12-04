/**
 * @file test_smp.c
 * @brief the start of the other cores (smp.c) and the balance between
 *        their run queues. make test runs QEMU with several cores
 *        (QEMU_SMP), so each run starts them.
 */

#include "ktest.h"

#include "kernel/acpi/acpi.h"
#include "kernel/cpu/cpu.h"
#include "kernel/memory/heap.h"
#include "kernel/process/process.h"
#include "kernel/scheduler/scheduler.h"
#include "common/memory.h"

KTEST(smp_every_core_of_the_madt_is_online)
{
    // the test kernel has no command line, so nothing limits the cores
    const acpi_info_t *acpi = acpi_info();
    uint32_t expected = acpi->cpu_count > 1 ? acpi->cpu_count : 1;
    if (expected > CPU_MAX)
    {
        expected = CPU_MAX;
    }
    KEXPECT_EQ(cpu_count, expected);

    for (uint32_t i = 0; i < cpu_count; i++)
    {
        KEXPECT(cpus[i].online);
        KEXPECT_EQ(cpus[i].index, i);
        KEXPECT(cpus[i].self == &cpus[i]);
        for (uint32_t j = i + 1; j < cpu_count; j++)
        {
            KEXPECT(cpus[i].apic_id != cpus[j].apic_id);
        }
    }
}

KTEST(smp_the_boot_core_runs_the_tests)
{
    KEXPECT(cpu_current() == &cpus[0]);
}

KTEST(smp_every_core_runs_the_scheduler)
{
    // each core with a timer (all of them in QEMU) has an idle task. a core
    // sets it up just after it is online, so the test waits a little
    for (uint32_t i = 0; i < cpu_count; i++)
    {
        for (uint32_t wait = 0; wait < 1000000 && !__atomic_load_n(&cpus[i].idle, __ATOMIC_ACQUIRE);
             wait++)
        {
            __asm__ volatile("pause");
        }
        KEXPECT(cpus[i].idle != NULL);
        KEXPECT(cpus[i].idle->cpu == i);
    }
}

/**
 * put a process that no core runs at the tail of the queue of a core. the
 * caller holds sched_lock, so no core takes it before the test removes it.
 */
static void queue_fake(cpu_t *cpu, process_t *proc)
{
    memset(proc, 0, sizeof(*proc));
    proc->state = PROC_STATE_READY;
    proc->cpu = cpu->index;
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

KTEST(smp_a_core_pulls_from_the_busiest_queue)
{
    if (cpu_count < 3)
    {
        return; // the test needs a busy core, a less busy one and the taker
    }

    // from the heap: a static array makes the i686 test kernel too large
    process_t *fake = kmalloc(3 * sizeof(process_t));
    KEXPECT(fake != NULL);
    if (!fake)
    {
        return;
    }
    cpu_t *busy = &cpus[1];
    cpu_t *less = &cpus[2];
    cpu_t *taker = &cpus[0];

    uint32_t flags = spin_lock_irqsave(&sched_lock);
    uint32_t pulls = taker->pulls;
    queue_fake(busy, &fake[0]);
    queue_fake(busy, &fake[1]);
    queue_fake(less, &fake[2]);

    // no core has the load that the caller asks for
    KEXPECT(scheduler_pull_locked(taker, 100) == NULL);

    // the head of the busiest queue moves to the queue of the taker
    KEXPECT(scheduler_pull_locked(taker, 1) == &fake[0]);
    KEXPECT_EQ(fake[0].cpu, taker->index);
    KEXPECT(taker->run_tail == &fake[0]);
    KEXPECT(busy->run_head == &fake[1]);
    KEXPECT_EQ(taker->pulls, pulls + 1);

    for (int i = 0; i < 3; i++)
    {
        scheduler_remove_locked(&fake[i]);
    }
    KEXPECT(busy->run_head == NULL);
    KEXPECT(less->run_head == NULL);
    scheduler_unlock(flags);
    kfree(fake);
}
