#include "irq.h"

#include "common/stdio.h"
#include "drivers/pci/pci_irq.h"
#include "kernel/cpu/cpu.h"
#include "kernel/klog/klog.h"
#include "kernel/random/random.h"

/**
 * @file irq.c
 * @brief kernel IRQ handler manager.
 *
 * one dispatcher is registered with the arch layer per line; it walks that
 * line's handler list and invokes every enabled handler. handler storage is a
 * fixed pool so there is no allocation on the interrupt path.
 */

#define IRQ_LINE_COUNT 16

struct irq_handler_entry
{
    irq_handler_fn handler; // driver callback, NULL if the slot is free
    const char *name;       // owner name for debugging
    uint32_t irq;           // line this handler is attached to
    uint32_t flags;         // request flags (reserved)
    bool enabled;           // whether this handler currently receives the line
};

// per-line handler tables. a slot with handler == NULL is free.
static struct irq_handler_entry handlers[IRQ_LINE_COUNT][IRQ_MAX_SHARED];

// the core that handles each line
static uint32_t line_cpu[IRQ_LINE_COUNT];

// the spins that irq_spread() waits for a core to set up its idle task
#define IDLE_WAIT_SPINS 1000000u

/**
 * count how many handlers on a line are currently enabled.
 */
static int enabled_count(uint32_t irq)
{
    int n = 0;
    for (int i = 0; i < IRQ_MAX_SHARED; i++)
    {
        if (handlers[irq][i].handler && handlers[irq][i].enabled)
        {
            n++;
        }
    }
    return n;
}

/**
 * unmask the line if it has an enabled handler, mask it otherwise. keeps the
 * hardware mask in sync with the handler list without callers thinking about it.
 */
static void sync_line_mask(uint32_t irq)
{
    if (enabled_count(irq) > 0)
    {
        arch_irq_enable(irq);
    }
    else
    {
        arch_irq_disable(irq);
    }
}

/**
 * shared dispatcher installed on every line. fans the interrupt out to all
 * enabled handlers registered for that line.
 */
static void irq_dispatch(uint32_t irq, trap_frame_t *frame)
{
    if (irq >= IRQ_LINE_COUNT)
    {
        return;
    }
    random_add_interrupt(irq);

    for (int i = 0; i < IRQ_MAX_SHARED; i++)
    {
        struct irq_handler_entry *e = &handlers[irq][i];
        if (e->handler && e->enabled)
        {
            e->handler(irq, frame);
        }
    }
}

void irq_manager_init(void)
{
    for (uint32_t irq = 0; irq < IRQ_LINE_COUNT; irq++)
    {
        for (int i = 0; i < IRQ_MAX_SHARED; i++)
        {
            handlers[irq][i].handler = 0;
        }
        // install one dispatcher per line; lines stay masked until a handler
        // is requested.
        arch_irq_register(irq, irq_dispatch);
        arch_irq_disable(irq);
    }
}

irq_handle_t *irq_request(uint32_t irq, irq_handler_fn handler, uint32_t flags, const char *name)
{
    if (irq >= IRQ_LINE_COUNT || !handler)
    {
        return 0;
    }

    for (int i = 0; i < IRQ_MAX_SHARED; i++)
    {
        struct irq_handler_entry *e = &handlers[irq][i];
        if (!e->handler)
        {
            e->handler = handler;
            e->name = name;
            e->irq = irq;
            e->flags = flags;
            e->enabled = true;
            sync_line_mask(irq);
            return e;
        }
    }

    // no free slot on this line.
    return 0;
}

void irq_free(irq_handle_t *handle)
{
    if (!handle)
    {
        return;
    }

    uint32_t irq = handle->irq;
    handle->handler = 0;
    handle->name = 0;
    handle->enabled = false;
    sync_line_mask(irq);
}

void irq_handler_set_enabled(irq_handle_t *handle, bool enabled)
{
    if (!handle || !handle->handler)
    {
        return;
    }

    handle->enabled = enabled;
    sync_line_mask(handle->irq);
}

void irq_dump(void)
{
    for (uint32_t irq = 0; irq < IRQ_LINE_COUNT; irq++)
    {
        for (int i = 0; i < IRQ_MAX_SHARED; i++)
        {
            struct irq_handler_entry *e = &handlers[irq][i];
            if (e->handler)
            {
                printf("IRQ %u: %s (%s)\r\n",
                       irq,
                       e->name ? e->name : "?",
                       e->enabled ? "enabled" : "disabled");
            }
        }
    }
}

bool irq_set_cpu(uint32_t irq, uint32_t cpu)
{
    if (irq >= IRQ_LINE_COUNT || !arch_irq_set_cpu(irq, cpu))
    {
        return false;
    }
    line_cpu[irq] = cpu;
    return true;
}

uint32_t irq_line_cpu(uint32_t irq)
{
    return irq < IRQ_LINE_COUNT ? line_cpu[irq] : 0;
}

/**
 * the next core in turn that runs the scheduler. such a core halts with
 * interrupts on; a core without a timer does not run the scheduler, and
 * gets no interrupts.
 * @param turn the turn counter; it moves past the core it returns.
 */
static uint32_t next_core(uint32_t *turn)
{
    for (uint32_t tries = 0; tries < cpu_count; tries++)
    {
        uint32_t cpu = (*turn)++ % cpu_count;
        if (__atomic_load_n(&cpus[cpu].idle, __ATOMIC_ACQUIRE))
        {
            return cpu;
        }
    }
    return 0;
}

void irq_spread(void)
{
    if (cpu_count < 2)
    {
        return;
    }

    // a core sets up its idle task just after it is online
    for (uint32_t i = 1; i < cpu_count; i++)
    {
        uint32_t spin = 0;
        while (!__atomic_load_n(&cpus[i].idle, __ATOMIC_ACQUIRE) && spin++ < IDLE_WAIT_SPINS)
        {
            __asm__ volatile("pause");
        }
    }

    // the turn starts at core 1: the boot core also has the timer tick
    uint32_t turn = 1;
    uint32_t moved = 0;
    for (uint32_t irq = 1; irq < IRQ_LINE_COUNT; irq++)
    {
        if (enabled_count(irq) > 0 && irq_set_cpu(irq, next_core(&turn)))
        {
            moved++;
        }
    }
    pci_irq_info_t info;
    for (uint32_t i = 0; pci_irq_info(i, &info); i++)
    {
        if ((info.mode == PCI_IRQ_MSI || info.mode == PCI_IRQ_MSIX) &&
            pci_irq_set_cpu(i, next_core(&turn)))
        {
            moved++;
        }
    }
    KLOG_INFO("irq: %u device interrupts spread over %u cores", moved, cpu_count);
}
