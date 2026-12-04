#pragma once

/**
 * @file cmdline.h
 * @brief the kernel command line that the bootloader gives: words split by
 *        spaces, each a flag ("nosmp") or a key and a value ("maxcpus=2").
 */

#include "common/boot/boot_info.h"
#include "common/stdint.h"

/**
 * keep a copy of the command line of the bootloader. call it once at boot,
 * after paging_init (the line is read through the direct map).
 * @param boot the boot information; cmdline_addr 0 means no line.
 */
void cmdline_init(const boot_info_t *boot);

/**
 * true if the command line has this word as a flag.
 * @param flag the word, for example "nosmp".
 */
bool cmdline_has(const char *flag);

/**
 * read the value of "key=N" from the command line, as a decimal number.
 * @param key the key, for example "maxcpus".
 * @param value receives the number if the key is there with a number.
 * @return true if value was set.
 */
bool cmdline_get_uint(const char *key, uint32_t *value);
