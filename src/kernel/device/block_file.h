#pragma once

/**
 * @file block_file.h
 * @brief reads of a disk or a partition through its node in /dev.
 */

#include "kernel/device/device.h"

/**
 * the device operations of a block device: read at any byte offset, and
 * the size. driver_data must be its block_device_t, with sectors of 512
 * bytes. the nodes cannot be written.
 *
 * a read goes to the driver, not through the block cache of the root. the
 * cache writes through, so both see the same data. a read error ends the
 * read early, like the end of the device: a caller that knows the size
 * must see a short read as an error.
 */
extern const device_ops_t block_file_ops;
