/**
 * @file test_smp.c
 * @brief the start of the other cores (smp.c). make test runs QEMU with
 *        several cores (QEMU_SMP), so each run starts them.
 */

#include "ktest.h"

#include "kernel/acpi/acpi.h"
#include "kernel/cpu/cpu.h"
#include "kernel/process/process.h"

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
