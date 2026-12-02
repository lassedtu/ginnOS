/**
 * @file change.c
 * @brief rat: the commands that change the installed packages, install
 *        and remove. they need root on a running system.
 */

#include "rat_cmd.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

/**
 * true if the person can change packages: root, or a root folder other
 * than "/" (an image that is not running).
 */
static bool may_change(const options_t *options, const char *command)
{
    if (geteuid() == 0 || strcmp(options->root, "/") != 0)
    {
        return true;
    }
    out_error("%s needs root; use su", command);
    return false;
}

/** the warning for a root image in RAM */
static void warn_if_in_ram(const rat_t *rat)
{
    if (rat_root_in_ram(rat))
    {
        out_warning("the root file system is in RAM; this change is lost at the next boot");
    }
}

int cmd_install(const options_t *options, int argc, char **argv)
{
    if (argc < 1)
    {
        out_error("install: give one or more package files (name-version-release-arch.rat)");
        return EXIT_USAGE;
    }
    if (!may_change(options, "install"))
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
        rat_package_t package;
        rat_error_t err;
        // read it once for the name, so the messages can use it
        if (rat_package_read(argv[i], NULL, &package, &err) != 0)
        {
            out_error("%s", err.message);
            status = EXIT_FAILED;
            continue;
        }
        if (rat_install_file(rat, argv[i], options->force ? RAT_FORCE : 0, out_note, NULL,
                             &err) != 0)
        {
            out_error("cannot install %s: %s", package.info.name, err.message);
            status = EXIT_FAILED;
        }
        else
        {
            printf("Installed %s %s-%ld.\n", package.info.name, package.info.version,
                   package.info.release);
        }
        rat_package_free(&package);
    }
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
    if (!may_change(options, "remove"))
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
