#pragma once

/**
 * @file rat_cmd.h
 * @brief the parts of the rat command that its source files share: the
 *        options, the command functions and the output helpers.
 */

#include <stdbool.h>
#include <stdint.h>

#include "rat.h"

/** the exit statuses */
#define EXIT_OK      0
#define EXIT_FAILED  1 // the command failed, or verify found differences
#define EXIT_USAGE   2

/** the options before and after the command name */
typedef struct
{
    const char *root; // "/" unless --root
    bool force;       // install --force
} options_t;

/**
 * a command.
 * @param argc the number of arguments after the command name.
 * @param argv the arguments after the command name.
 * @return the exit status.
 */
typedef int (*command_fn_t)(const options_t *options, int argc, char **argv);

int cmd_install(const options_t *options, int argc, char **argv);
int cmd_remove(const options_t *options, int argc, char **argv);
int cmd_list(const options_t *options, int argc, char **argv);
int cmd_info(const options_t *options, int argc, char **argv);
int cmd_files(const options_t *options, int argc, char **argv);
int cmd_owner(const options_t *options, int argc, char **argv);
int cmd_verify(const options_t *options, int argc, char **argv);

/** print "rat: <message>" on stderr (printf format) */
void out_error(const char *format, ...) __attribute__((format(printf, 1, 2)));

/** print "rat: warning: <message>" on stderr (printf format) */
void out_warning(const char *format, ...) __attribute__((format(printf, 1, 2)));

/** a librat note callback: prints "rat: <text>" on stderr */
void out_note(void *context, const char *text);

/** a size for a person: "980 B", "12.5 KiB", "3.2 MiB" */
void out_size(uint64_t bytes, char *buffer, size_t size);

/**
 * open the root, and say what the person must know: an interrupted change
 * that was finished, or one that is pending.
 * @return the handle, or NULL after an error message.
 */
rat_t *open_root(const options_t *options, bool write);
