#pragma once

/**
 * @file root.h
 * @brief init: the check of the root file system at boot.
 */

#include <sys/types.h>

/**
 * check the root file system, and allow the writes to it. the kernel
 * mounts it read-only. does not return if the computer must restart: after
 * a repair, or after the shell that a problem starts.
 */
void prepare_root(void);

/**
 * start the shell on the console, in a session of its own.
 * @return its process id, or -1.
 */
pid_t start_shell(void);
