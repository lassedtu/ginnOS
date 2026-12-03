/**
 * @file output.c
 * @brief rat: messages on stderr, sizes, and opening the root with the
 *        messages that go with it.
 */

#include "rat_cmd.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

void out_error(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    fputs("rat: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
}

void out_warning(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    fputs("rat: warning: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
}

void out_note(void *context, const char *text)
{
    if (context)
    {
        out_progress_end(context); // the note goes on a line of its own
    }
    fprintf(stderr, "rat: %s\n", text);
}

void out_size(uint64_t bytes, char *buffer, size_t size)
{
    static const char *const units[] = {"KiB", "MiB", "GiB", "TiB"};
    if (bytes < 1024)
    {
        snprintf(buffer, size, "%u B", (unsigned)bytes);
        return;
    }
    // tenths of the unit, without floating point
    uint64_t value = bytes;
    int unit = -1;
    while (value >= 1024 * 1024 && unit < 2)
    {
        value /= 1024;
        unit++;
    }
    unit++;
    uint64_t tenths = value * 10 / 1024;
    snprintf(buffer, size, "%u.%u %s", (unsigned)(tenths / 10), (unsigned)(tenths % 10),
             units[unit]);
}

rat_t *open_root(const options_t *options, bool write)
{
    rat_error_t err;
    rat_t *rat = rat_open(options->root, write, &err);
    if (!rat)
    {
        out_error("%s", err.message);
        return NULL;
    }
    if (rat_recovered(rat))
    {
        out_error("%s", rat_recovered(rat));
    }
    if (rat_pending(rat))
    {
        out_warning("a change was interrupted; run rat install or rat remove as root to "
                    "finish it");
    }
    return rat;
}

void out_progress(void *context, const char *file, uint64_t done, uint64_t total)
{
    progress_t *progress = context;
    if (!progress || !isatty(2))
    {
        return;
    }
    char have[32];
    out_size(done, have, sizeof(have));
    if (total > 0)
    {
        char all[32];
        out_size(total, all, sizeof(all));
        fprintf(stderr, "\r%s  %3u%%  %s of %s ", file, (unsigned)(done * 100 / total), have,
                all);
    }
    else
    {
        fprintf(stderr, "\r%s  %s ", file, have);
    }
    progress->shown = true;
}

void out_progress_end(progress_t *progress)
{
    if (progress->shown)
    {
        fputc('\n', stderr);
        progress->shown = false;
    }
}

bool arg_is_file(const char *argument)
{
    size_t n = strlen(argument);
    return strchr(argument, '/') || (n > 4 && strcmp(argument + n - 4, ".rat") == 0);
}

void warn_if_index_old(const rat_index_t *index)
{
    int64_t today = (int64_t)(time(NULL) / 86400);
    int64_t age = today - index->generated_days;
    if (age > INDEX_OLD_DAYS)
    {
        out_warning("the package index is %lld days old; run rat update", (long long)age);
    }
}

bool need_root(const options_t *options, const char *command)
{
    if (geteuid() == 0 || strcmp(options->root, "/") != 0)
    {
        return true;
    }
    out_error("%s needs root; use su", command);
    return false;
}

/** the columns of stdout, or 0 when it is not a terminal */
static int stdout_width(void)
{
    struct winsize size;
    if (!isatty(1) || ioctl(1, TIOCGWINSZ, &size) != 0)
    {
        return 0;
    }
    return size.ws_col > 0 ? size.ws_col : 80;
}

void out_description(const char *text, int used)
{
    int width = stdout_width();
    // a character in the last column makes some terminals go to the next
    // line before the '\n', which then gives an empty line
    int room = width - used - 1;
    size_t length = strlen(text);
    int characters = 0;
    for (size_t i = 0; i < length; i++)
    {
        characters += ((unsigned char)text[i] & 0xc0) != 0x80;
    }
    if (width == 0 || characters <= room)
    {
        printf("%s\n", text);
        return;
    }
    if (room < 4)
    {
        printf("\n");
        return;
    }
    // keep room - 3 characters, then "..."; a cut never splits a UTF-8 sequence
    int keep = room - 3;
    size_t end = 0;
    for (int kept = 0; end < length; end++)
    {
        if (((unsigned char)text[end] & 0xc0) != 0x80 && kept++ == keep)
        {
            break;
        }
    }
    printf("%.*s...\n", (int)end, text);
}
