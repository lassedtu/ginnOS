#pragma once

/**
 * @file block_file.h
 * @brief a disk or a partition as a file, through its node in /dev.
 */

#include "kernel/device/device.h"

/**
 * the device operations of a block device: read and write at any byte
 * offset, the size, and fsync. driver_data must be its block_device_t,
 * with sectors of 512 bytes.
 *
 * the data goes to the driver, not through the block cache of the root.
 * the cache writes through, so a read here sees what the file system
 * wrote. but the cache does not see a write here: a program must not
 * write to a file system that is mounted for writes, and the kernel must
 * mount a file system again after a write to it. as on Linux, nothing
 * stops root from this.
 *
 * an error ends a read or a write early, like the end of the device: a
 * caller that knows the size must see a short count as an error.
 */
extern const device_ops_t block_file_ops;
