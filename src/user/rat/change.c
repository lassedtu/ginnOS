/**
 * @file change.c
 * @brief rat: the commands that change the installed packages, install
 *        and remove. they need root on a running system.
 */

#include "rat_cmd.h"

#include <stdio.h>

/** the warning for a root image in RAM */
static void warn_if_in_ram(const rat_t *rat)
{
    if (rat_root_in_ram(rat))
    {
        out_warning("the root file system is in RAM; this change is lost at the next boot");
    }
}

/** install a package file. @return the exit status */
static int install_file(rat_t *rat, const options_t *options, const char *path)
{
    rat_package_t package;
    rat_error_t err;
    // read it once for the name, so the messages can use it
    if (rat_package_read(path, NULL, &package, &err) != 0)
    {
        out_error("%s", err.message);
        return EXIT_FAILED;
    }
    int status = EXIT_OK;
    if (rat_install_file(rat, path, options->force ? RAT_FORCE : 0, out_note, NULL, &err) != 0)
    {
        out_error("cannot install %s: %s", package.info.name, err.message);
        status = EXIT_FAILED;
    }
    else
    {
        printf("Installed %s %s-%ld from a file that is not from the repository.\n",
               package.info.name, package.info.version, package.info.release);
    }
    rat_package_free(&package);
    return status;
}

/** install a package of the index by name. @return the exit status */
static int install_name(rat_t *rat, const options_t *options, const rat_index_t *index,
                        const char *name)
{
    progress_t progress = {false};
    rat_error_t err;
    int result = rat_install_name(rat, name, options->force ? RAT_FORCE : 0, out_note,
                                  out_progress, &progress, &err);
    out_progress_end(&progress);
    if (result != 0)
    {
        out_error("cannot install %s: %s", name, err.message);
        return EXIT_FAILED;
    }
    const rat_remote_t *remote = rat_index_find(index, name);
    if (remote)
    {
        printf("Installed %s %s-%ld.\n", name, remote->info.version, remote->info.release);
    }
    return EXIT_OK;
}

int cmd_install(const options_t *options, int argc, char **argv)
{
    if (argc < 1)
    {
        out_error("install: give one or more package names or package files");
        return EXIT_USAGE;
    }
    if (!need_root(options, "install"))
    {
        return EXIT_FAILED;
    }
    rat_t *rat = open_root(options, true);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    warn_if_in_ram(rat);

    // the index is read here only for the warning about its age and the
    // version in the message; rat_install_name reads and checks it again
    rat_index_t index = {0};
    rat_error_t err;
    bool have_index = false;
    for (int i = 0; i < argc && !have_index; i++)
    {
        if (!arg_is_file(argv[i]))
        {
            have_index = rat_index_load(rat, &index, &err) == 0;
            if (have_index)
            {
                warn_if_index_old(&index);
            }
            break;
        }
    }

    int status = EXIT_OK;
    for (int i = 0; i < argc; i++)
    {
        int one = arg_is_file(argv[i]) ? install_file(rat, options, argv[i])
                                        : install_name(rat, options, &index, argv[i]);
        if (one != EXIT_OK)
        {
            status = one;
        }
    }
    rat_index_free(&index);
    rat_close(rat);
    return status;
}

int cmd_remove(const options_t *options, int argc, char **argv)
{
    if (argc < 1)
    {
        out_error("remove: give one or more package names");
        return EXIT_USAGE;
    }
    if (!need_root(options, "remove"))
    {
        return EXIT_FAILED;
    }
    rat_t *rat = open_root(options, true);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    warn_if_in_ram(rat);

    int status = EXIT_OK;
    for (int i = 0; i < argc; i++)
    {
        rat_info_t info;
        rat_error_t err;
        if (rat_info(rat, argv[i], &info, &err) != 0)
        {
            out_error("%s", err.message);
            status = EXIT_FAILED;
            continue;
        }
        if (rat_remove(rat, argv[i], out_note, NULL, &err) != 0)
        {
            out_error("cannot remove %s: %s", argv[i], err.message);
            status = EXIT_FAILED;
        }
        else
        {
            printf("Removed %s %s-%ld.\n", info.name, info.version, info.release);
        }
        rat_info_free(&info);
    }
    rat_close(rat);
    return status;
}
