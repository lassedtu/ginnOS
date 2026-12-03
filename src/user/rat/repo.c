/**
 * @file repo.c
 * @brief rat: the commands of the repository: update, search and clean.
 */

#include "rat_cmd.h"

#include <stdio.h>
#include <string.h>

int cmd_update(const options_t *options, int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
    {
        out_error("update: takes no arguments");
        return EXIT_USAGE;
    }
    if (!need_root(options, "update"))
    {
        return EXIT_FAILED;
    }
    rat_t *rat = open_root(options, true);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    progress_t progress = {false};
    rat_update_t result;
    rat_error_t err;
    int status = EXIT_OK;
    int r = rat_update(rat, out_progress, &progress, &result, &err);
    out_progress_end(&progress);
    if (r != 0)
    {
        out_error("%s", err.message);
        status = EXIT_FAILED;
    }
    else if (result.sequence == result.old_sequence)
    {
        printf("The package index is up to date (%d package%s, %s).\n", result.count,
               result.count == 1 ? "" : "s", result.generated);
    }
    else
    {
        printf("Updated the package index: %d package%s, %s.\n", result.count,
               result.count == 1 ? "" : "s", result.generated);
    }
    rat_close(rat);
    return status;
}

int cmd_search(const options_t *options, int argc, char **argv)
{
    if (argc > 1)
    {
        out_error("search: give one word, or none to list all packages");
        return EXIT_USAGE;
    }
    rat_t *rat = open_root(options, false);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    rat_index_t index;
    rat_error_t err;
    if (rat_index_load(rat, &index, &err) != 0)
    {
        out_error("%s", err.message);
        rat_close(rat);
        return EXIT_FAILED;
    }
    warn_if_index_old(&index);

    const char *word = argc == 1 ? argv[0] : "";
    // the columns are as wide as the longest name and version that match
    int name_width = 4;
    int version_width = 7;
    int found = 0;
    for (int i = 0; i < index.count; i++)
    {
        const rat_remote_t *remote = &index.packages[i];
        if (rat_remote_matches(remote, word))
        {
            int n = (int)strlen(remote->info.name);
            name_width = n > name_width ? n : name_width;
            n = (int)strlen(remote->info.version) + 1 + snprintf(NULL, 0, "%ld",
                                                                  remote->info.release);
            version_width = n > version_width ? n : version_width;
            found++;
        }
    }
    for (int i = 0; i < index.count; i++)
    {
        const rat_remote_t *remote = &index.packages[i];
        if (!rat_remote_matches(remote, word))
        {
            continue;
        }
        rat_info_t info;
        rat_error_t ignored;
        bool installed = rat_info(rat, remote->info.name, &info, &ignored) == 0;
        if (installed)
        {
            rat_info_free(&info);
        }
        char version[RAT_VERSION_MAX + 24];
        snprintf(version, sizeof(version), "%s-%ld", remote->info.version, remote->info.release);
        // an installed package has a '*' before its name
        printf("%c %-*s  %-*s  ", installed ? '*' : ' ', name_width, remote->info.name,
               version_width, version);
        out_description(remote->info.description, name_width + version_width + 6);
    }
    int status = EXIT_OK;
    if (found == 0)
    {
        out_error("no package matches \"%s\"", word);
        status = EXIT_FAILED;
    }
    rat_index_free(&index);
    rat_close(rat);
    return status;
}

int cmd_clean(const options_t *options, int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
    {
        out_error("clean: takes no arguments");
        return EXIT_USAGE;
    }
    if (!need_root(options, "clean"))
    {
        return EXIT_FAILED;
    }
    rat_t *rat = open_root(options, true);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    uint64_t freed;
    rat_error_t err;
    int status = EXIT_OK;
    if (rat_clean(rat, &freed, &err) != 0)
    {
        out_error("%s", err.message);
        status = EXIT_FAILED;
    }
    else
    {
        char size[32];
        out_size(freed, size, sizeof(size));
        printf("Removed %s of downloaded packages.\n", size);
    }
    rat_close(rat);
    return status;
}
