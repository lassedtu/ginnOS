/**
 * @file list.h
 * @brief Run a command line: lists of pipelines joined by ; & && ||.
 */

#pragma once

#include "sh.h"

/**
 * check the syntax of a tokenized line, then run it. sets
 * shell_last_exit_code (2 on a syntax error, and nothing runs).
 */
void list_run(const token_list_t *t);
