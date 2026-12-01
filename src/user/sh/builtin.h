/**
 * @file builtin.h
 * @brief The commands that the shell runs itself.
 */

#pragma once

#include "sh.h"

#include <stdbool.h>

/**
 * true if name is a builtin (cd, exit, export, jobs, ...).
 */
bool builtin_is(const char *name);

/**
 * run a builtin in this process.
 * @param words the command and its arguments (words[0] is a builtin).
 * @return its exit status.
 */
int builtin_call(token_list_t *words);
