/**
 * @file redir.h
 * @brief A pipeline and the redirections of its commands.
 */

#pragma once

#include "sh.h"

#include <stdbool.h>

#define PIPELINE_MAX 8 // commands in one pipeline (a job has at most 8 processes)
#define REDIR_MAX 8    // redirections on one command

typedef enum
{
    REDIR_IN,     // n<file
    REDIR_OUT,    // n>file (truncate)
    REDIR_APPEND, // n>>file
    REDIR_DUP,    // n>&m, n<&m: n becomes a copy of m
    REDIR_CLOSE,  // n>&-, n<&-
} redir_type_t;

typedef struct
{
    int fd;            // the descriptor it changes
    redir_type_t type;
    char *target;      // the file, or the descriptor m as text
} redir_t;

/**
 * one command of a pipeline: its words and its redirections, in the
 * order they are done.
 */
typedef struct
{
    token_list_t words;
    redir_t redirs[REDIR_MAX];
    int redir_count;
} pipeline_stage_t;

/**
 * a pipeline: cmd1 | cmd2 | cmd3.
 */
typedef struct
{
    pipeline_stage_t stages[PIPELINE_MAX];
    int count;
} pipeline_t;

/**
 * make a pipeline from the tokens start to end (not included): words,
 * pipes and redirections only (the syntax is already checked).
 * @return false (with a message on stderr) when it has too many commands
 *         or redirections.
 */
bool pipeline_parse(const token_list_t *tokens, int start, int end, pipeline_t *pipeline);

/**
 * expand the variables in the words and redirection targets.
 * @return false (with a message on stderr) when they do not fit.
 */
bool pipeline_expand(pipeline_t *pipeline);

/**
 * do a command's redirections in this process.
 * @return false (with a message on stderr) at the first that fails.
 */
bool redirections_apply(const pipeline_stage_t *stage);
