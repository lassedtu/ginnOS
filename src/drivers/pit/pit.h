#pragma once

#include "common/stdint.h"

// default PIT interrupt frequency in Hz (scheduler tick rate).
#define PIT_FREQUENCY_HZ 100u

/**
 * initializes the PIT timer.
 *
 * @param frequency desired interrupt frequency in Hz.
 */
void pit_initialize(uint32_t frequency);

/**
 * returns the number of PIT interrupts since initialization.
 *
 * @return number of timer ticks since PIT initialization.
 */
uint64_t pit_get_ticks(void);

/**
 * wait for a time with PIT channel 2, without interrupts. the wait is a
 * busy loop, for short waits in boot code (the start of the other cores).
 * only one core may use channel 2 at a time; the APIC timer calibration at
 * boot also uses it.
 *
 * @param us the time to wait, in microseconds.
 */
void pit_delay_us(uint32_t us);
