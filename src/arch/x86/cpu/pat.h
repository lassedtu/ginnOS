#pragma once

/**
 * @file pat.h
 * @brief the page attribute table: write-combining for the framebuffer.
 */

#include "common/stdint.h"

/**
 * program the PAT of the core that runs the call so that a page with PWT
 * set and PCD clear is write-combining. the boot core calls it at boot,
 * before such pages are mapped; each other core calls it when it starts,
 * because all cores must give a page the same memory type.
 */
void pat_init(void);

/**
 * true if pat_init could set up write-combining (the CPU has a PAT).
 */
bool pat_has_write_combining(void);
