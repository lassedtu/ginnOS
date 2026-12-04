#pragma once

/**
 * the user half of an address space: the page tables, the areas (vma.h)
 * and the program break. the threads of a process use one user space
 * together; it is freed when the last of them lets it go.
 */

#include "common/stdint.h"
#include "kernel/memory/vma.h"
#include "kernel/sync/mutex.h"
#include "kernel/cpu/cpu.h"
#include "arch/arch.h"

typedef struct user_space
{
    volatile uint32_t users;     // the processes (threads) that use it (atomic)
    volatile uint32_t cpu_mask[CPU_MAX / 32]; // the cores that have it loaded (atomic bits)
    addr_space_t page_directory; // the page tables (the kernel half is shared)
    vma_table_t vmas;            // what is mapped in the user half
    uintptr_t brk;               // the program break (for sbrk)
    mutex_t lock;                // held by a memory syscall (mmap, sbrk, fork) of a thread
} user_space_t;

/**
 * make an empty user space with one user.
 * @return the space, or NULL if there is no memory.
 */
user_space_t *user_space_create(void);

/**
 * add a user to a space (a new thread that shares it).
 * @param space the space.
 * @return space.
 */
user_space_t *user_space_get(user_space_t *space);

/**
 * remove a user from a space. the last user frees it: its pages, its page
 * tables and the object. a process that lets go of its own space must
 * load other page tables first (user_space_activate), because a thread on
 * another core can free the space at once.
 * @param space the space, or NULL (nothing is done).
 */
void user_space_put(user_space_t *space);

/**
 * load the page tables of a space on the core that runs the call, and keep
 * the cpu_mask of the old and the new space right: a TLB shootdown goes to
 * the cores in the mask. every change of address space goes through here.
 * call it with interrupts off.
 * @param space the space, or NULL for the kernel's page tables.
 */
void user_space_activate(user_space_t *space);

/**
 * true if the core has the space loaded now.
 * @param space the space.
 * @param core the index of the core.
 */
bool user_space_on_cpu(const user_space_t *space, uint32_t core);
