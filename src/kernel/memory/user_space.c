#include "kernel/sync/atomic.h"
#include "user_space.h"
#include "kernel/memory/heap.h"
#include "kernel/process/process.h"
#include "common/memory.h"

user_space_t *user_space_create(void)
{
    user_space_t *space = kmalloc(sizeof(user_space_t));
    if (!space)
    {
        return NULL;
    }
    memset(space, 0, sizeof(*space));
    space->page_directory = arch_create_address_space();
    if (space->page_directory == ADDR_SPACE_NONE)
    {
        kfree(space);
        return NULL;
    }
    vma_table_init(&space->vmas);
    mutex_init(&space->lock);
    space->users = 1;
    return space;
}

user_space_t *user_space_get(user_space_t *space)
{
    atomic_inc(&space->users);
    return space;
}

void user_space_put(user_space_t *space)
{
    if (!space)
    {
        return;
    }
    // masked: this core must not switch to the current process's space
    // while it is freed
    uint32_t flags = arch_irq_save();
    bool last = atomic_dec_and_test(&space->users);
    if (last && cpu_current()->active_space == space)
    {
        // the kernel stacks are in the kernel half, so they stay mapped
        user_space_activate(NULL);
    }
    arch_irq_restore(flags);
    if (last)
    {
        arch_destroy_address_space(space->page_directory);
        kfree(space);
    }
}

void user_space_activate(user_space_t *space)
{
    cpu_t *cpu = cpu_current();
    user_space_t *old = cpu->active_space;
    uint32_t word = cpu->index / 32;
    uint32_t bit = 1u << (cpu->index % 32);

    // the bit is set before the load: a shootdown that does not see it
    // changed the page tables before this core reads them
    if (space)
    {
        __atomic_fetch_or(&space->cpu_mask[word], bit, __ATOMIC_SEQ_CST);
    }
    arch_switch_address_space(space ? space->page_directory : arch_kernel_address_space());
    cpu->active_space = space;

    // the load dropped the old entries, so the old space needs no more
    // shootdowns on this core
    if (old && old != space)
    {
        __atomic_fetch_and(&old->cpu_mask[word], ~bit, __ATOMIC_SEQ_CST);
    }
}

bool user_space_on_cpu(const user_space_t *space, uint32_t core)
{
    uint32_t word = __atomic_load_n(&space->cpu_mask[core / 32], __ATOMIC_SEQ_CST);
    return (word & (1u << (core % 32))) != 0;
}
