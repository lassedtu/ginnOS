#pragma once

/**
 * @file igb.h
 * @brief Intel gigabit network cards of the igb family: the 82576 (QEMU's
 *        "-device igb"), the I210 and the I211.
 */

#include "common/stdint.h"

/**
 * find the igb cards, set them up and register each as an eth interface.
 * the link comes up later; an interrupt reports it.
 * @return the number of cards that work.
 */
uint32_t igb_init(void);
