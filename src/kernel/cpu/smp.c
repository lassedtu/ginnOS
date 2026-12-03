/**
 * @file smp.c
 * @brief start the other cores at boot (smp_init in cpu.h).
 *
 * the boot core starts the cores in the order of the ACPI MADT, one at a
 * time. each core gets its cpu_t and a stack, and the arch code
 * starts it (arch_cpu_start). a core that does not answer is left out,
 * and the cores after it are not started. for now each core waits in its
 * idle loop; the scheduler does not give it processes yet.
 */

#include "kernel/cpu/cpu.h"

#include "arch/arch.h"
#include "kernel/acpi/acpi.h"
#include "kernel/cmdline.h"
#include "kernel/klog/klog.h"
#include "kernel/memory/pmm.h"
#include "kernel/process/process.h"
#include "kernel/scheduler/scheduler.h"

/**
 * the most cores to run, from the command line ("nosmp", "maxcpus=N").
 */
static uint32_t core_limit(void)
{
    if (cmdline_has("nosmp"))
    {
        return 1;
    }

    uint32_t limit;
    if (cmdline_get_uint("maxcpus", &limit))
    {
        if (limit == 0)
        {
            return 1;
        }
        return limit < CPU_MAX ? limit : CPU_MAX;
    }
    return CPU_MAX;
}

void smp_init(void)
{
    const acpi_info_t *acpi = acpi_info();
    uint32_t limit = core_limit();
    if (acpi->cpu_count <= 1 || limit <= 1)
    {
        KLOG_INFO("smp: 1 core");
        return;
    }
    if (!arch_smp_prepare(&cpus[0]))
    {
        KLOG_WARN("smp: the other cores cannot start; 1 core");
        return;
    }

    bool all_started = true;
    for (uint32_t i = 0; i < acpi->cpu_count && cpu_count < limit; i++)
    {
        uint32_t apic_id = acpi->cpu_apic_ids[i];
        if (apic_id == cpus[0].apic_id)
        {
            continue;
        }

        cpu_t *cpu = &cpus[cpu_count];
        cpu->self = cpu;
        cpu->index = cpu_count;
        cpu->apic_id = apic_id;
        // pages from the PMM, as the static idle stack of the boot core: the
        // kernel stack slots are for processes (PROCESS_MAX of them)
        cpu->idle_stack = (uintptr_t)pmm_alloc_contiguous(KERNEL_STACK_SIZE / PAGE_SIZE);
        if (cpu->idle_stack == 0)
        {
            KLOG_WARN("smp: no memory for the stack of core %u", cpu->index);
            break;
        }

        if (!arch_cpu_start(cpu))
        {
            // the stack stays: the core can still start late and use it
            KLOG_WARN("smp: the core with APIC id %u does not start", apic_id);
            all_started = false;
            break;
        }
        cpu_count++;
    }

    arch_smp_finish(all_started);
    KLOG_INFO("smp: %u of %u cores started", cpu_count, acpi->cpu_count);
}

void cpu_ap_main(cpu_t *cpu, bool has_timer)
{
    __atomic_store_n(&cpu->online, true, __ATOMIC_RELEASE);

    if (!has_timer)
    {
        KLOG_WARN("smp: core %u has no timer and runs no processes", cpu->index);
    }
    else if (!scheduler_run_core())
    {
        KLOG_WARN("smp: no memory for the idle task of core %u", cpu->index);
    }
    for (;;)
    {
        arch_safe_halt();
    }
}
