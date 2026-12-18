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
 * the node of the root partition has the block cache of the root as its
 * block_device_t, so both see the same data. the node of the whole disk
 * goes to the driver: a write there does not reach the cache. in both
 * cases, a program must not write to a file system that is mounted for
 * writes, because the file system keeps its superblock in memory. as on
 * Linux, nothing stops root from this.
 *
 * an error ends a read or a write early, like the end of the device: a
 * caller that knows the size must see a short count as an error.
 */
extern const device_ops_t block_file_ops;
