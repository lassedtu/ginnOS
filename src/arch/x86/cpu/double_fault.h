#pragma once

/**
 * double-fault handling through a task gate.
 *
 * a kernel stack overflow faults on the stack's guard page, and the CPU then
 * fails to push the page-fault frame onto that same stack: a double fault.
 * an ordinary interrupt gate would push onto the dead stack again and triple
 * fault (a silent reset), so vector 8 is a task gate instead. the CPU
 * switches to a separate TSS with its own stack, and the handler reports a
 * "kernel stack overflow" panic with the overflowing process and a backtrace.
 */

#include "common/stdint.h"

/**
 * install the double-fault task of the boot core and point IDT vector 8 at
 * it. call after gdt_initialize() and exception_initialize().
 */
void double_fault_initialize(void);

/**
 * give a core its own double-fault stack (in its TSS). the boot core gets
 * one from double_fault_initialize(); each other core calls this after its
 * gdt_initialize(), with its kernel page tables live.
 * @param core the index of the core.
 * @param stack_top the top of a stack that only this core uses for it.
 */
void double_fault_init_core(uint32_t core, uintptr_t stack_top);
