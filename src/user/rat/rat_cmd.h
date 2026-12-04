#pragma once

/**
 * @file rat_cmd.h
 * @brief the parts of the rat command that its source files share: the
 *        options, the command functions and the output helpers.
 */

#include <stdbool.h>
#include <stddef.h>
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
    bool force;       // install, upgrade and remove --force
    bool downgrade;   // install --downgrade
    bool yes;         // upgrade and autoremove -y: no question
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
int cmd_autoremove(const options_t *options, int argc, char **argv);
int cmd_list(const options_t *options, int argc, char **argv);
int cmd_info(const options_t *options, int argc, char **argv);
int cmd_files(const options_t *options, int argc, char **argv);
int cmd_owner(const options_t *options, int argc, char **argv);
int cmd_verify(const options_t *options, int argc, char **argv);
int cmd_update(const options_t *options, int argc, char **argv);
int cmd_search(const options_t *options, int argc, char **argv);
int cmd_clean(const options_t *options, int argc, char **argv);
int cmd_upgrade(const options_t *options, int argc, char **argv);

/** print "rat: <message>" on stderr (printf format) */
void out_error(const char *format, ...) __attribute__((format(printf, 1, 2)));

/** print "rat: warning: <message>" on stderr (printf format) */
void out_warning(const char *format, ...) __attribute__((format(printf, 1, 2)));

/**
 * a librat note callback: prints "rat: <text>" on stderr. the context is
 * NULL, or the progress_t of a download, whose line is ended first.
 */
void out_note(void *context, const char *text);

/** a size for a person: "980 B", "12.5 KiB", "3.2 MiB" */
void out_size(uint64_t bytes, char *buffer, size_t size);

/** the state of the progress line of the downloads */
typedef struct
{
    bool shown; // a progress line is on the screen and has no '\n' yet
} progress_t;

/**
 * a librat progress callback: one line on stderr that is written again,
 * only when stderr is a terminal. the context is a progress_t.
 */
void out_progress(void *context, const char *file, uint64_t done, uint64_t total);

/** end the progress line, when one is shown */
void out_progress_end(progress_t *progress);

/**
 * true if the person can change the root: root, or a root folder other
 * than "/" (an image that is not running). prints a message when false.
 */
bool need_root(const options_t *options, const char *command);

/**
 * print a description and '\n'. when stdout is a terminal, the text
 * stops before the last column, with "..." where it was cut.
 * @param used the columns that the line has before the description.
 */
void out_description(const char *text, int used);

/** true if an argument is a package file and not a package name */
bool arg_is_file(const char *argument);

/** the days after which the index is old: a warning, not a failure */
#define INDEX_OLD_DAYS 30

/** warn when the index is older than INDEX_OLD_DAYS */
void warn_if_index_old(const rat_index_t *index);

/**
 * open the root, and say what the person must know: an interrupted change
 * that was finished, or one that is pending.
 * @return the handle, or NULL after an error message.
 */
rat_t *open_root(const options_t *options, bool write);
