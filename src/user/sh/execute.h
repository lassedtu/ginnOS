/**
 * @file execute.h
 * @brief Run a pipeline as a job.
 */

#pragma once

#include "redir.h"

/**
 * run a pipeline: each command in a forked child, the children in one
 * process group. sets shell_last_exit_code (127 if no command could run).
 * @param pipeline the expanded pipeline.
 * @param background true: do not wait for it.
 * @param command its text, for the job table.
 */
void execute_pipeline(pipeline_t *pipeline, int background, const char *command);
