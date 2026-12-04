/**
 * @file test_tlb.c
 * @brief the TLB shootdown (tlb.c) reaches the right cores. make test runs
 *        QEMU with several cores (QEMU_SMP); with one core, the tests only
 *        check that nothing is sent.
 */

#include "ktest.h"

#include "arch/arch.h"
#include "common/memory.h"
#include "kernel/cpu/cpu.h"
#include "kernel/memory/memory_layout.h"
#include "kernel/memory/tlb.h"
#include "kernel/memory/user_space.h"

static void read_counts(uint32_t *counts)
{
    for (uint32_t i = 0; i < cpu_count; i++)
    {
        counts[i] = __atomic_load_n(&cpus[i].tlb_flushes, __ATOMIC_ACQUIRE);
    }
}

KTEST(tlb_kernel_shootdown_reaches_every_other_core)
{
    uint32_t before[CPU_MAX];
    uint32_t after[CPU_MAX];
    read_counts(before);

    tlb_shootdown_kernel(KSTACK_REGION_BASE, KSTACK_REGION_BASE + 4096);

    // the call returns only when each core has flushed
    read_counts(after);
    uint32_t self = cpu_current()->index;
    for (uint32_t i = 0; i < cpu_count; i++)
    {
        KEXPECT_EQ(after[i], before[i] + (i == self ? 0u : 1u));
    }
}

KTEST(tlb_user_shootdown_goes_only_to_the_cores_in_the_mask)
{
    static user_space_t space;
    memset(&space, 0, sizeof(space));
    uint32_t target = cpu_count > 1 ? 1 : 0;
    space.cpu_mask[0] = 1u << target;

    uint32_t before[CPU_MAX];
    uint32_t after[CPU_MAX];
    read_counts(before);

    tlb_shootdown_user(&space, 0x400000, 0x400000 + 64 * 4096);

    read_counts(after);
    uint32_t self = cpu_current()->index;
    for (uint32_t i = 0; i < cpu_count; i++)
    {
        uint32_t expected = (i == target && i != self) ? 1u : 0u;
        KEXPECT_EQ(after[i], before[i] + expected);
    }
}

KTEST(tlb_user_shootdown_with_an_empty_mask_sends_nothing)
{
    static user_space_t space;
    memset(&space, 0, sizeof(space));

    uint32_t before[CPU_MAX];
    uint32_t after[CPU_MAX];
    read_counts(before);

    tlb_shootdown_user(&space, 0x400000, 0x401000);

    read_counts(after);
    for (uint32_t i = 0; i < cpu_count; i++)
    {
        KEXPECT_EQ(after[i], before[i]);
    }
}

KTEST(tlb_activate_keeps_the_mask_of_the_core)
{
    user_space_t *space = user_space_create();
    KEXPECT(space != NULL);
    if (!space)
    {
        return;
    }
    uint32_t self = cpu_current()->index;

    uint32_t flags = arch_irq_save();
    user_space_activate(space);
    bool loaded = user_space_on_cpu(space, self);
    bool current = cpu_current()->active_space == space;
    user_space_activate(NULL);
    arch_irq_restore(flags);

    KEXPECT(loaded);
    KEXPECT(current);
    KEXPECT(!user_space_on_cpu(space, self));
    KEXPECT(cpu_current()->active_space == NULL);
    user_space_put(space);
}
