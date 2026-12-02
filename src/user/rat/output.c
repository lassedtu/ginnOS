/**
 * @file output.c
 * @brief rat: messages on stderr, sizes, and opening the root with the
 *        messages that go with it.
 */

#include "rat_cmd.h"

#include <stdarg.h>
#include <stdio.h>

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
    (void)context;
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
