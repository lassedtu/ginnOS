#pragma once

#include "common/boot/boot_info.h"
#include "kernel/device/device.h"

// the console's device number, Linux's for tty0 (st_rdev; ttyname)
#define CONSOLE_DEVICE_NUMBER DEVICE_NUMBER(4, 0)

/**
 * initialize the console driver.
 * chooses the framebuffer backend when the bootloader provided a graphics-mode
 * framebuffer, otherwise the VGA text backend. must be called before any other
 * console functions are used.
 * @param boot boot information (carries the framebuffer description).
 */
void console_initialize(const boot_info_t *boot);

/**
 * write a single character to the console. safe from any context,
 * including interrupt handlers.
 * @param c the character to write
 */
void console_putchar(char c);

/**
 * write a null-terminated string to the console. safe from any context.
 * @param str the string to write
 */
void console_write(const char *str);

/**
 * write a buffer to the console as one update: the whole buffer is drawn,
 * then the caret is placed and the display flushed once. translates \n to
 * \r\n. this is the write syscall's path to the terminal. process context
 * only: it may sleep until another process's write has finished.
 * @param buf bytes to write (need not be null-terminated).
 * @param len number of bytes.
 */
void console_write_bytes(const char *buf, uint32_t len);

/**
 * stop locking the console: a panic is printing and the CPU will halt, so
 * nothing else runs, and the panic may have hit while the lock was held.
 */
void console_panic_mode(void);

/**
 * the size of the console in character cells.
 * @param rows receives the number of rows.
 * @param cols receives the number of columns.
 */
void console_size(uint32_t *rows, uint32_t *cols);

/**
 * take the console lock, unless a panic is printing. the console is the
 * kernel's drawer on the framebuffer, so a change of the screen mode holds
 * it too (as Linux changes the mode with console_lock held).
 * @return the interrupt state for console_lock_release().
 */
uint32_t console_lock_acquire(void);

/**
 * release the console lock that console_lock_acquire() took.
 * @param flags the value console_lock_acquire() returned.
 */
void console_lock_release(uint32_t flags);
