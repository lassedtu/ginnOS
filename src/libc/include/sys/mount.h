#pragma once

/**
 * @file mount.h
 * @brief change how a file system is mounted (root only), as on Linux.
 */

#define MS_RDONLY  1  // no writes
#define MS_REMOUNT 32 // change the flags of a mount that exists

/**
 * allow the writes to a file system that is mounted read-only. ginnOS has
 * no other mounts than those that the kernel makes, so flags must be
 * MS_REMOUNT.
 * @param source not used.
 * @param target the mount point, for example "/".
 * @param type not used.
 * @param flags MS_REMOUNT. with MS_RDONLY too, the call fails.
 * @param data not used.
 * @return 0, or -1 with errno EPERM for other users, EINVAL for other flags
 *         or if nothing is mounted at the target, or EIO.
 */
int mount(const char *source, const char *target, const char *type, unsigned long flags,
          const void *data);
