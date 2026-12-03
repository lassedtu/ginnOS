/**
 * @file cpu.c
 * @brief the data of each core (per-CPU data).
 */

#include "kernel/cpu/cpu.h"

#include "common/stddef.h"

_Static_assert(offsetof(cpu_t, self) == CPU_SELF, "cpu_t: CPU_SELF");
_Static_assert(offsetof(cpu_t, kernel_sp) == CPU_KERNEL_SP, "cpu_t: CPU_KERNEL_SP");
_Static_assert(offsetof(cpu_t, user_sp) == CPU_USER_SP, "cpu_t: CPU_USER_SP");

cpu_t cpus[CPU_MAX];
bool cpu_ready;
uint32_t cpu_count = 1;

void cpu_init_boot(void)
{
    cpu_t *cpu = &cpus[0];
    cpu->self = cpu;
    cpu->index = 0;
    cpu->online = true;
    arch_cpu_set_base(cpu);
    cpu_ready = true;
}
