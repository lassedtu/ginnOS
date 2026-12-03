#include "pit.h"
#include "kernel/sync/atomic.h"

#include "arch/arch.h"
#include "arch/x86/cpu/io.h"
#include "kernel/irq/irq.h"
#include "kernel/device/device.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/time/timer.h"
#include "kernel/process/process.h"
#include "common/string.h"

enum
{
    PIT_CHANNEL0_DATA = 0x40,     // channel 0 data port
    PIT_CHANNEL2_DATA = 0x42,     // channel 2 data port
    PIT_COMMAND = 0x43,           // command port
    PIT_INPUT_FREQUENCY = 1193182 // input frequency of the PIT in Hz
};

// port 0x61: bit 0 is the gate of channel 2, bit 1 the speaker, bit 5 the
// output of channel 2
#define PORT_61         0x61
#define GATE2           0x01u
#define SPEAKER         0x02u
#define OUT2            0x20u
#define CHANNEL2_MODE0  0xB0u // channel 2, low then high byte, mode 0

// a 16-bit count lasts at most 54 ms; a longer delay is done in parts
#define DELAY_PART_US 50000u

enum
{
    PIT_COMMAND_BINARY = 0x00,      // 16-bit binary mode
    PIT_COMMAND_MODE3 = 0x06,       // mode 3 (square wave generator)
    PIT_COMMAND_ACCESS_LOHI = 0x30, // access mode: lobyte/hibyte
    PIT_COMMAND_CHANNEL0 = 0x00     // channel 0
};

static volatile uint64_t ticks = 0; // number of PIT interrupts since initialization

/**
 * PIT interrupt handler
 * increments the tick count and notifies the scheduler.
 */
static void pit_irq_handler(uint32_t irq, trap_frame_t *frame)
{
    (void)irq;

    uint64_t now = __atomic_add_fetch(&ticks, 1, __ATOMIC_SEQ_CST);
    process_account_tick(arch_frame_is_user(frame));
    timer_tick(now);
    scheduler_tick();
}

void pit_initialize(uint32_t frequency)
{
    uint16_t divisor;

    if (frequency == 0)
    {
        frequency = PIT_FREQUENCY_HZ;
    }

    /* if frequency is very small (e.g. 1 Hz), PIT_INPUT_FREQUENCY / frequency
    can exceed 65535, which overflows the uint16_t*/
    uint32_t raw_divisor = PIT_INPUT_FREQUENCY / frequency;
    if (raw_divisor > 0xFFFF)
        raw_divisor = 0xFFFF;
    divisor = (uint16_t)raw_divisor;

    // register the timer handler on IRQ0; irq_request unmasks the line.
    irq_request(0, pit_irq_handler, IRQ_FLAG_NONE, "pit");

    uint8_t command =
        PIT_COMMAND_CHANNEL0 |
        PIT_COMMAND_ACCESS_LOHI |
        PIT_COMMAND_MODE3 |
        PIT_COMMAND_BINARY;

    io_outb(PIT_COMMAND, command);

    io_outb(PIT_CHANNEL0_DATA, divisor & 0xFF);
    io_outb(PIT_CHANNEL0_DATA, divisor >> 8);

    // announce ourselves to the device registry.
    static device_t pit_device;
    strncpy(pit_device.name, "pit", DEVICE_NAME_MAX - 1);
    pit_device.name[DEVICE_NAME_MAX - 1] = '\0';
    pit_device.type = DEVICE_TYPE_TIMER;
    pit_device.ops = 0;
    pit_device.driver_data = 0;
    device_register(&pit_device);
}

/**
 * returns the number of PIT interrupts since initialization.
 */
uint64_t pit_get_ticks(void)
{
    // a plain 64-bit load is two 32-bit loads on i686, and a tick between
    // them would tear the value: one atomic load (cmpxchg8b) cannot
    return atomic_read64(&ticks);
}

void pit_delay_us(uint32_t us)
{
    while (us > 0)
    {
        uint32_t part = us > DELAY_PART_US ? DELAY_PART_US : us;
        // 1193 counts per ms (the input is 1.193182 MHz); a 32-bit product,
        // because i686 has no 64-bit division in the kernel
        uint32_t count = part * (PIT_INPUT_FREQUENCY / 1000u) / 1000u;
        if (count == 0)
        {
            count = 1;
        }

        // gate off and speaker off while the count is loaded
        uint8_t port61 = io_inb(PORT_61);
        io_outb(PORT_61, (uint8_t)(port61 & ~(GATE2 | SPEAKER)));

        // in mode 0 the output goes low when the mode is set and high when
        // the count gets to 0
        io_outb(PIT_COMMAND, CHANNEL2_MODE0);
        io_outb(PIT_CHANNEL2_DATA, (uint8_t)(count & 0xFF));
        io_outb(PIT_CHANNEL2_DATA, (uint8_t)(count >> 8));
        io_outb(PORT_61, (uint8_t)((port61 & ~SPEAKER) | GATE2));

        while (!(io_inb(PORT_61) & OUT2))
        {
            __asm__ volatile("pause");
        }
        io_outb(PORT_61, (uint8_t)(port61 & ~(GATE2 | SPEAKER)));
        us -= part;
    }
}
