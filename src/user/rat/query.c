/**
 * @file query.c
 * @brief rat: the commands that only read, list, info, files, owner and
 *        verify. they need no root.
 */

#include "rat_cmd.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/**
 * the mark of an installed package in rat list: '+' when the index has
 * a newer version, '-' when the index does not have the package, else ' '.
 */
static char list_mark(const rat_index_t *index, const rat_info_t *info)
{
    if (!index)
    {
        return ' ';
    }
    const rat_remote_t *remote = rat_index_find(index, info->name);
    if (!remote)
    {
        return '-';
    }
    return rat_version_compare(remote->info.version, remote->info.release, info->version,
                               info->release) > 0
               ? '+'
               : ' ';
}

/** on a terminal, say what the marks of rat list mean */
static void explain_marks(bool newer, bool gone)
{
    if (!isatty(1))
    {
        return;
    }
    if (newer)
    {
        printf("+ the repository has a newer version (rat upgrade installs it)\n");
    }
    if (gone)
    {
        printf("- the repository does not have this package\n");
    }
}

int cmd_list(const options_t *options, int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
    {
        out_error("list: takes no arguments");
        return EXIT_USAGE;
    }
    rat_t *rat = open_root(options, false);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    rat_info_t *infos;
    int count;
    rat_error_t err;
    int status = EXIT_OK;
    if (rat_list(rat, &infos, &count, &err) != 0)
    {
        out_error("%s", err.message);
        status = EXIT_FAILED;
    }
    else
    {
        // the columns are as wide as the longest name and version
        int name_width = 4;
        int version_width = 7;
        char version[RAT_VERSION_MAX + 24];
        for (int i = 0; i < count; i++)
        {
            int n = (int)strlen(infos[i].name);
            name_width = n > name_width ? n : name_width;
            n = snprintf(version, sizeof(version), "%s-%ld", infos[i].version, infos[i].release);
            version_width = n > version_width ? n : version_width;
        }
        // without an index there are no marks, and that is not an error
        rat_index_t index;
        rat_error_t ignored;
        bool have_index = rat_index_load(rat, &index, &ignored) == 0;
        bool newer = false;
        bool gone = false;
        for (int i = 0; i < count; i++)
        {
            char mark = list_mark(have_index ? &index : NULL, &infos[i]);
            newer = newer || mark == '+';
            gone = gone || mark == '-';
            snprintf(version, sizeof(version), "%s-%ld", infos[i].version, infos[i].release);
            printf("%c %-*s  %-*s  ", mark, name_width, infos[i].name, version_width, version);
            out_description(infos[i].description, name_width + version_width + 6);
        }
        explain_marks(newer, gone);
        if (have_index)
        {
            rat_index_free(&index);
        }
        if (count == 0 && isatty(1))
        {
            printf("No packages are installed.\n");
        }
        rat_infos_free(infos, count);
    }
    rat_close(rat);
    return status;
}

/** print the fields of a package */
static void print_info(const rat_info_t *info)
{
    char size[32];
    out_size(info->installed_size, size, sizeof(size));
    printf("Name:          %s\n", info->name);
    printf("Version:       %s-%ld\n", info->version, info->release);
    printf("Architecture:  %s\n", info->arch);
    printf("Size:          %s\n", size);
    printf("Licence:       %s\n", info->licence[0] ? info->licence : "(not given)");
    printf("Description:   %s\n", info->description);
    if (info->depend_count > 0)
    {
        printf("Depends:      ");
        for (int i = 0; i < info->depend_count; i++)
        {
            char text[RAT_NAME_MAX + RAT_VERSION_MAX + 32];
            rat_depend_text(&info->depends[i], text, sizeof(text));
            printf("%s %s", i ? "," : "", text);
        }
        printf("\n");
    }
    if (info->installed)
    {
        printf("Installed:     %s\n", info->installed);
        printf("Reason:        %s\n",
               info->as_depend ? "installed for another package" : "installed by name");
    }
}

/** print the installed packages that need a package, when there are some */
static void print_needed_by(rat_t *rat, const char *name)
{
    rat_info_t *infos;
    int count;
    rat_error_t err;
    if (rat_list(rat, &infos, &count, &err) != 0)
    {
        return;
    }
    int found = 0;
    for (int i = 0; i < count; i++)
    {
        for (int j = 0; j < infos[i].depend_count; j++)
        {
            if (strcmp(infos[i].depends[j].name, name) == 0)
            {
                printf("%s %s", found ? "," : "Needed by:    ", infos[i].name);
                found++;
            }
        }
    }
    if (found > 0)
    {
        printf("\n");
    }
    rat_infos_free(infos, count);
}

/**
 * print a package of the index that is not installed.
 * @return false if there is no index or it does not have the package.
 */
static bool print_from_index(rat_t *rat, const char *name)
{
    rat_index_t index;
    rat_error_t err;
    if (rat_index_load(rat, &index, &err) != 0)
    {
        return false;
    }
    const rat_remote_t *remote = rat_index_find(&index, name);
    if (remote)
    {
        char download[32];
        out_size(remote->size, download, sizeof(download));
        print_info(&remote->info);
        printf("Download:      %s\n", download);
        printf("Installed:     no\n");
    }
    rat_index_free(&index);
    return remote != NULL;
}

int cmd_info(const options_t *options, int argc, char **argv)
{
    if (argc != 1)
    {
        out_error("info: give one package name or package file");
        return EXIT_USAGE;
    }
    rat_error_t err;
    if (arg_is_file(argv[0]))
    {
        rat_package_t package;
        if (rat_package_read(argv[0], NULL, &package, &err) != 0)
        {
            out_error("%s", err.message);
            return EXIT_FAILED;
        }
        print_info(&package.info);
        printf("Files:         %d\n", package.count);
        rat_package_free(&package);
        return EXIT_OK;
    }

    rat_t *rat = open_root(options, false);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    rat_info_t info;
    int status = EXIT_OK;
    if (rat_info(rat, argv[0], &info, &err) == 0)
    {
        print_info(&info);
        print_needed_by(rat, info.name);
        rat_info_free(&info);
    }
    else if (!print_from_index(rat, argv[0]))
    {
        out_error("no package %s is installed or in the index", argv[0]);
        status = EXIT_FAILED;
    }
    rat_close(rat);
    return status;
}

int cmd_files(const options_t *options, int argc, char **argv)
{
    if (argc != 1)
    {
        out_error("files: give one package name");
        return EXIT_USAGE;
    }
    rat_t *rat = open_root(options, false);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    rat_entry_t *entries;
    int count;
    rat_error_t err;
    int status = EXIT_OK;
    if (rat_files(rat, argv[0], &entries, &count, &err) != 0)
    {
        out_error("%s", err.message);
        status = EXIT_FAILED;
    }
    else
    {
        for (int i = 0; i < count; i++)
        {
            const rat_entry_t *e = &entries[i];
            if (e->type == RAT_ENTRY_DIR)
            {
                printf("/%s/\n", e->path);
            }
            else if (e->type == RAT_ENTRY_LINK)
            {
                printf("/%s -> %s\n", e->path, e->target);
            }
            else
            {
                printf("/%s\n", e->path);
            }
        }
        rat_entries_free(entries, count);
    }
    rat_close(rat);
    return status;
}

/**
 * an absolute path without "." and ".." parts, from the working folder
 * when it is relative. symbolic links are not followed: rat records the
 * paths as the package has them.
 * @return 0, or -1 if the path is too long.
 */
static int absolute_path(const char *path, char out[PATH_MAX])
{
    char joined[PATH_MAX];
    if (path[0] == '/')
    {
        snprintf(joined, sizeof(joined), "%s", path);
    }
    else
    {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof(cwd)) ||
            snprintf(joined, sizeof(joined), "%s/%s", cwd, path) >= (int)sizeof(joined))
        {
            return -1;
        }
    }
    size_t used = 0;
    for (char *part = strtok(joined, "/"); part; part = strtok(NULL, "/"))
    {
        if (strcmp(part, ".") == 0)
        {
            continue;
        }
        if (strcmp(part, "..") == 0)
        {
            while (used > 0 && out[--used] != '/')
            {
            }
            continue;
        }
        size_t n = strlen(part);
        if (used + n + 2 > PATH_MAX)
        {
            return -1;
        }
        out[used++] = '/';
        memcpy(out + used, part, n);
        used += n;
    }
    if (used == 0)
    {
        out[used++] = '/';
    }
    out[used] = '\0';
    return 0;
}

int cmd_owner(const options_t *options, int argc, char **argv)
{
    if (argc < 1)
    {
        out_error("owner: give one or more paths");
        return EXIT_USAGE;
    }
    rat_t *rat = open_root(options, false);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    int status = EXIT_OK;
    for (int i = 0; i < argc; i++)
    {
        char path[PATH_MAX];
        char name[RAT_NAME_MAX + 1];
        rat_error_t err;
        if (absolute_path(argv[i], path) != 0)
        {
            out_error("%s: the path is too long", argv[i]);
            status = EXIT_FAILED;
        }
        else if (rat_owner(rat, path, name, &err) != 0)
        {
            out_error("%s", err.message);
            status = EXIT_FAILED;
        }
        else
        {
            printf("%s: %s\n", path, name[0] ? name : "base system");
        }
    }
    rat_close(rat);
    return status;
}

/** a verify note: "<package>: <difference>" on stdout */
static void verify_note(void *context, const char *text)
{
    printf("%s: %s\n", (const char *)context, text);
}

/** verify one package. @return the exit status */
static int verify_one(rat_t *rat, const char *name, bool quiet_when_ok)
{
    int problems;
    rat_error_t err;
    if (rat_verify(rat, name, verify_note, (void *)name, &problems, &err) != 0)
    {
        out_error("%s", err.message);
        return EXIT_FAILED;
    }
    if (problems == 0 && !quiet_when_ok)
    {
        printf("%s: ok\n", name);
    }
    return problems == 0 ? EXIT_OK : EXIT_FAILED;
}

int cmd_verify(const options_t *options, int argc, char **argv)
{
    rat_t *rat = open_root(options, false);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    int status = EXIT_OK;
    if (argc > 0)
    {
        for (int i = 0; i < argc; i++)
        {
            if (verify_one(rat, argv[i], false) != EXIT_OK)
            {
                status = EXIT_FAILED;
            }
        }
    }
    else
    {
        rat_info_t *infos;
        int count;
        rat_error_t err;
        if (rat_list(rat, &infos, &count, &err) != 0)
        {
            out_error("%s", err.message);
            status = EXIT_FAILED;
        }
        else
        {
            for (int i = 0; i < count; i++)
            {
                if (verify_one(rat, infos[i].name, false) != EXIT_OK)
                {
                    status = EXIT_FAILED;
                }
            }
            rat_infos_free(infos, count);
        }
    }
    rat_close(rat);
    return status;
}
