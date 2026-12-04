/**
 * @file change.c
 * @brief rat: the commands that change the installed packages, install,
 *        upgrade and remove. they need root on a running system.
 */

#include "rat_cmd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/** the warning for a root image in RAM */
static void warn_if_in_ram(const rat_t *rat)
{
    if (rat_root_in_ram(rat))
    {
        out_warning("the root file system is in RAM; this change is lost at the next boot");
    }
}

/** the librat flags of the options. --force also skips the checks of the depends */
static unsigned install_flags(const options_t *options)
{
    return (options->force ? RAT_FORCE | RAT_NODEPS : 0) |
           (options->downgrade ? RAT_DOWNGRADE : 0);
}

/**
 * the installed version of a package, before a change.
 * @return true if it is installed; then free old with rat_info_free.
 */
static bool installed_before(rat_t *rat, const char *name, rat_info_t *old)
{
    rat_error_t ignored;
    return rat_info(rat, name, old, &ignored) == 0;
}

/**
 * print what an install did: "Installed lua 5.4.9-1." or "Upgraded lua
 * 5.4.9-1 to 5.4.9-2.", and the end of the line.
 * @param old the version before, or NULL when there was none.
 */
static void print_done(const rat_info_t *old, const rat_info_t *info, const char *end)
{
    if (!old)
    {
        printf("Installed %s %s-%ld%s\n", info->name, info->version, info->release, end);
        return;
    }
    bool newer = rat_version_compare(info->version, info->release, old->version,
                                     old->release) > 0;
    printf("%s %s %s-%ld to %s-%ld%s\n", newer ? "Upgraded" : "Downgraded", info->name,
           old->version, old->release, info->version, info->release, end);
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
    rat_info_t old;
    bool upgrade = installed_before(rat, package.info.name, &old);
    int status = EXIT_OK;
    if (rat_install_file(rat, path, install_flags(options), out_note, NULL, &err) != 0)
    {
        out_error("cannot install %s: %s", package.info.name, err.message);
        status = EXIT_FAILED;
    }
    else
    {
        print_done(upgrade ? &old : NULL, &package.info,
                   " from a file that is not from the repository.");
    }
    if (upgrade)
    {
        rat_info_free(&old);
    }
    rat_package_free(&package);
    return status;
}

/**
 * install or upgrade a package of the index by name.
 * @param flags more librat flags than those of the options (RAT_DEPEND).
 * @param err gets the reason of a failure, which is not printed.
 * @return 0, or -1.
 */
static int install_name_quiet(rat_t *rat, const options_t *options, const rat_index_t *index,
                              const char *name, unsigned flags, rat_error_t *err)
{
    rat_info_t old;
    bool upgrade = installed_before(rat, name, &old);
    progress_t progress = {false};
    int result = rat_install_name(rat, name, install_flags(options) | flags, out_note,
                                  out_progress, &progress, err);
    out_progress_end(&progress);
    const rat_remote_t *remote = rat_index_find(index, name);
    if (result == 0 && remote)
    {
        print_done(upgrade ? &old : NULL, &remote->info, ".");
    }
    if (upgrade)
    {
        rat_info_free(&old);
    }
    return result;
}

/**
 * a named package that is installed in the version of the index: one
 * that only other packages needed is now marked as one that the person
 * asked for, so rat autoremove keeps it. any other is an error, as before.
 * @param status gets EXIT_FAILED after an error.
 * @return true if the package is installed in the version of the index.
 */
static bool same_installed(rat_t *rat, const rat_step_t *step, int *status)
{
    rat_info_t info;
    const rat_info_t *remote = &step->remote->info;
    if (!installed_before(rat, remote->name, &info))
    {
        return false;
    }
    bool same = rat_version_compare(info.version, info.release, remote->version,
                                    remote->release) == 0;
    bool was_depend = info.as_depend;
    rat_info_free(&info);
    if (!same)
    {
        return false;
    }
    rat_error_t err;
    if (!was_depend)
    {
        out_error("cannot install %s: %s %s-%ld is already installed", remote->name,
                  remote->name, remote->version, remote->release);
        *status = EXIT_FAILED;
    }
    else if (rat_set_reason(rat, remote->name, false, &err) != 0)
    {
        out_error("%s", err.message);
        *status = EXIT_FAILED;
    }
    else
    {
        printf("%s %s-%ld is already installed; rat autoremove now keeps it.\n", remote->name,
               remote->version, remote->release);
    }
    return true;
}

/** print the packages that the steps add for the named ones: "Also needed: ..." */
static void print_also_needed(const rat_step_t *steps, int count)
{
    bool any = false;
    for (int i = 0; i < count; i++)
    {
        const rat_info_t *info = &steps[i].remote->info;
        if (steps[i].as_depend)
        {
            printf("%s %s %s-%ld", any ? "," : "Also needed:", info->name, info->version,
                   info->release);
            any = true;
        }
    }
    if (any)
    {
        printf(".\n");
    }
}

/**
 * install the packages of the index with the packages that they need,
 * each package in its own change, the depends first. after a failed
 * install the next steps do not start: they can need the package that
 * failed.
 * @return the exit status.
 */
static int install_names(rat_t *rat, const options_t *options, const rat_index_t *index,
                         int count, char **names)
{
    rat_step_t *steps;
    int step_count;
    rat_error_t err;
    if (rat_resolve(rat, index, (const char *const *)names, count, &steps, &step_count, &err) !=
        0)
    {
        out_error("cannot install: %s", err.message);
        return EXIT_FAILED;
    }
    print_also_needed(steps, step_count);
    int status = EXIT_OK;
    for (int i = 0; i < step_count; i++)
    {
        const char *name = steps[i].remote->info.name;
        if (!steps[i].as_depend && same_installed(rat, &steps[i], &status))
        {
            continue;
        }
        if (install_name_quiet(rat, options, index, name, steps[i].as_depend ? RAT_DEPEND : 0,
                               &err) != 0)
        {
            out_error("cannot install %s: %s", name, err.message);
            status = EXIT_FAILED;
            if (i + 1 < step_count)
            {
                printf("The other packages were not installed.\n");
            }
            break;
        }
    }
    rat_steps_free(steps);
    return status;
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

    // the names first: a package file can need a package of the index
    char *names[argc];
    int name_count = 0;
    for (int i = 0; i < argc; i++)
    {
        if (!arg_is_file(argv[i]))
        {
            names[name_count++] = argv[i];
        }
    }
    int status = EXIT_OK;
    if (name_count > 0)
    {
        rat_index_t index;
        rat_error_t err;
        if (rat_index_load(rat, &index, &err) != 0)
        {
            out_error("%s", err.message);
            status = EXIT_FAILED;
        }
        else
        {
            warn_if_index_old(&index);
            status = install_names(rat, options, &index, name_count, names);
            rat_index_free(&index);
        }
    }
    for (int i = 0; i < argc; i++)
    {
        int one = arg_is_file(argv[i]) ? install_file(rat, options, argv[i]) : EXIT_OK;
        if (one != EXIT_OK)
        {
            status = one;
        }
    }
    rat_close(rat);
    return status;
}

/** ask "Continue? [y/N]", unless -y. @return true to go on */
static bool ask(const options_t *options)
{
    if (options->yes)
    {
        return true;
    }
    printf("Continue? [y/N] ");
    fflush(stdout);
    char answer[16];
    if (!fgets(answer, sizeof(answer), stdin))
    {
        printf("\n");
        return false;
    }
    return strcmp(answer, "y\n") == 0 || strcmp(answer, "Y\n") == 0 ||
           strcmp(answer, "yes\n") == 0;
}

/**
 * remove the packages, each in its own change. a package that another
 * package of the list needs is tried again after the others, while that
 * makes progress, so the order of the names does not matter.
 * @return the number of packages that were not removed.
 */
static int remove_all(rat_t *rat, unsigned flags, int count, char **names)
{
    bool tried_out[count > 0 ? count : 1]; // removed, or not installed
    rat_error_t errors[count > 0 ? count : 1];
    int left = 0;
    for (int i = 0; i < count; i++)
    {
        rat_info_t info;
        tried_out[i] = rat_info(rat, names[i], &info, &errors[i]) != 0;
        if (tried_out[i])
        {
            out_error("%s", errors[i].message);
            continue;
        }
        rat_info_free(&info);
        left++;
    }
    int failed = count - left;

    bool progress = true;
    while (left > 0 && progress)
    {
        progress = false;
        for (int i = 0; i < count; i++)
        {
            rat_info_t info;
            if (tried_out[i] || rat_info(rat, names[i], &info, &errors[i]) != 0)
            {
                continue;
            }
            if (rat_remove(rat, names[i], flags, out_note, NULL, &errors[i]) == 0)
            {
                printf("Removed %s %s-%ld.\n", info.name, info.version, info.release);
                tried_out[i] = true;
                left--;
                progress = true;
            }
            rat_info_free(&info);
        }
    }
    for (int i = 0; i < count; i++)
    {
        if (!tried_out[i])
        {
            out_error("cannot remove %s: %s", names[i], errors[i].message);
        }
    }
    return left + failed;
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
    int status = remove_all(rat, options->force ? RAT_NODEPS : 0, argc, argv) == 0
                     ? EXIT_OK
                     : EXIT_FAILED;

    rat_info_t *infos;
    int count;
    rat_error_t err;
    if (rat_unneeded(rat, &infos, &count, &err) == 0)
    {
        if (count > 0)
        {
            printf("%d %s not needed now; rat autoremove removes %s.\n", count,
                   count == 1 ? "package is" : "packages are", count == 1 ? "it" : "them");
        }
        rat_infos_free(infos, count);
    }
    rat_close(rat);
    return status;
}

int cmd_autoremove(const options_t *options, int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
    {
        out_error("autoremove: takes no arguments");
        return EXIT_USAGE;
    }
    if (!options->yes && !isatty(0))
    {
        out_error("autoremove: the input is not a terminal, so rat cannot ask; add -y");
        return EXIT_USAGE;
    }
    if (!need_root(options, "autoremove"))
    {
        return EXIT_FAILED;
    }
    rat_t *rat = open_root(options, true);
    if (!rat)
    {
        return EXIT_FAILED;
    }
    rat_info_t *infos;
    int count;
    rat_error_t err;
    if (rat_unneeded(rat, &infos, &count, &err) != 0)
    {
        out_error("%s", err.message);
        rat_close(rat);
        return EXIT_FAILED;
    }
    int status = EXIT_OK;
    if (count == 0)
    {
        printf("Every installed package is needed.\n");
    }
    else
    {
        int name_width = 4;
        for (int i = 0; i < count; i++)
        {
            int n = (int)strlen(infos[i].name);
            name_width = n > name_width ? n : name_width;
        }
        printf("%d %s that nothing needs:\n", count, count == 1 ? "package" : "packages");
        char *names[count];
        for (int i = 0; i < count; i++)
        {
            printf("  %-*s  %s-%ld\n", name_width, infos[i].name, infos[i].version,
                   infos[i].release);
            names[i] = infos[i].name;
        }
        if (!ask(options))
        {
            printf("Nothing was changed.\n");
            status = EXIT_FAILED;
        }
        else
        {
            fflush(stdout);
            warn_if_in_ram(rat);
            // only packages of the list need them, so the checks can only
            // stop two packages that need each other
            status = remove_all(rat, RAT_NODEPS, count, names) == 0 ? EXIT_OK : EXIT_FAILED;
        }
    }
    rat_infos_free(infos, count);
    rat_close(rat);
    return status;
}

/**
 * keep the packages of the list that have one of the names. a name that
 * is not installed is an error; one that has no upgrade gets a line.
 * @return the new count, or -1 after an error message (then the list
 *         is as it was).
 */
static int keep_named(rat_t *rat, const rat_index_t *index, rat_upgradable_t *items, int count,
                      int argc, char **argv)
{
    bool wanted[count > 0 ? count : 1];
    memset(wanted, 0, sizeof(wanted));
    for (int a = 0; a < argc; a++)
    {
        int found = -1;
        for (int i = 0; i < count && found < 0; i++)
        {
            found = strcmp(items[i].installed.name, argv[a]) == 0 ? i : -1;
        }
        rat_info_t info;
        rat_error_t err;
        if (found >= 0)
        {
            wanted[found] = true;
        }
        else if (rat_info(rat, argv[a], &info, &err) != 0)
        {
            out_error("%s", err.message);
            return -1;
        }
        else
        {
            if (rat_index_find(index, info.name))
            {
                printf("%s %s-%ld is the newest version.\n", info.name, info.version,
                       info.release);
            }
            else
            {
                printf("%s %s-%ld stays: the repository does not have it.\n", info.name,
                       info.version, info.release);
            }
            rat_info_free(&info);
        }
    }
    int kept = 0;
    for (int i = 0; i < count; i++)
    {
        if (wanted[i])
        {
            rat_upgradable_t moved = items[i];
            items[i] = items[kept];
            items[kept++] = moved;
        }
    }
    for (int i = kept; i < count; i++)
    {
        rat_info_free(&items[i].installed);
    }
    return kept;
}

/**
 * show the upgrades, the new packages that they need, and the download
 * size, and ask.
 * @return true to go on.
 */
static bool confirm(rat_t *rat, const options_t *options, const rat_step_t *steps, int count)
{
    uint64_t download = 0;
    int name_width = 4;
    int upgrades = 0;
    for (int i = 0; i < count; i++)
    {
        int n = (int)strlen(steps[i].remote->info.name);
        name_width = n > name_width ? n : name_width;
        download += steps[i].remote->size;
        upgrades += steps[i].installed;
    }
    printf("%d %s to upgrade:\n", upgrades, upgrades == 1 ? "package" : "packages");
    for (int i = 0; i < count; i++)
    {
        const rat_info_t *remote = &steps[i].remote->info;
        rat_info_t old;
        if (steps[i].installed && installed_before(rat, remote->name, &old))
        {
            printf("  %-*s  %s-%ld -> %s-%ld\n", name_width, remote->name, old.version,
                   old.release, remote->version, remote->release);
            rat_info_free(&old);
        }
    }
    if (upgrades < count)
    {
        printf("%d new %s that %s:\n", count - upgrades,
               count - upgrades == 1 ? "package" : "packages",
               upgrades == 1 ? "it needs" : "they need");
        for (int i = 0; i < count; i++)
        {
            const rat_info_t *remote = &steps[i].remote->info;
            if (!steps[i].installed)
            {
                printf("  %-*s  %s-%ld\n", name_width, remote->name, remote->version,
                       remote->release);
            }
        }
    }
    char size[32];
    out_size(download, size, sizeof(size));
    printf("Download: %s.\n", size);
    return ask(options);
}

/**
 * do the steps, each in its own change, with RAT_DEPEND: an upgrade
 * keeps the mark of the package, and a new package is a depend. a step
 * that fails is tried again after the others, while that makes
 * progress: a file can move from one package to another, and the
 * package that drops it must go first.
 * @return the number of steps that failed.
 */
static int upgrade_all(rat_t *rat, const options_t *options, const rat_index_t *index,
                       const rat_step_t *steps, int count)
{
    bool done[count > 0 ? count : 1];
    rat_error_t errors[count > 0 ? count : 1];
    memset(done, 0, sizeof(done));
    int left = count;
    bool progress = true;
    while (left > 0 && progress)
    {
        progress = false;
        for (int i = 0; i < count; i++)
        {
            if (!done[i] && install_name_quiet(rat, options, index, steps[i].remote->info.name,
                                               RAT_DEPEND, &errors[i]) == 0)
            {
                done[i] = true;
                left--;
                progress = true;
            }
        }
    }
    for (int i = 0; i < count; i++)
    {
        if (!done[i])
        {
            out_error("cannot %s %s: %s", steps[i].installed ? "upgrade" : "install",
                      steps[i].remote->info.name, errors[i].message);
        }
    }
    return left;
}

/**
 * find the packages that the upgrades need, show everything, ask, and
 * do it.
 * @param all true when the person gave no names.
 * @return the exit status.
 */
static int run_upgrades(rat_t *rat, const options_t *options, const rat_index_t *index,
                        const rat_upgradable_t *items, int count, bool all)
{
    if (count == 0)
    {
        if (all)
        {
            printf("All installed packages are the newest versions.\n");
        }
        return EXIT_OK;
    }
    const char *names[count];
    for (int i = 0; i < count; i++)
    {
        names[i] = items[i].installed.name;
    }
    rat_step_t *steps;
    int step_count;
    rat_error_t err;
    if (rat_resolve(rat, index, names, count, &steps, &step_count, &err) != 0)
    {
        out_error("cannot upgrade: %s", err.message);
        return EXIT_FAILED;
    }
    int status = EXIT_OK;
    if (!confirm(rat, options, steps, step_count))
    {
        printf("Nothing was changed.\n");
        status = EXIT_FAILED;
    }
    else
    {
        fflush(stdout); // the list comes before the notes of the changes, on stderr
        warn_if_in_ram(rat);
        status = upgrade_all(rat, options, index, steps, step_count) == 0 ? EXIT_OK
                                                                           : EXIT_FAILED;
    }
    rat_steps_free(steps);
    return status;
}

int cmd_upgrade(const options_t *options, int argc, char **argv)
{
    if (!options->yes && !isatty(0))
    {
        out_error("upgrade: the input is not a terminal, so rat cannot ask; add -y");
        return EXIT_USAGE;
    }
    if (!need_root(options, "upgrade"))
    {
        return EXIT_FAILED;
    }
    rat_t *rat = open_root(options, true);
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

    int status = EXIT_OK;
    rat_upgradable_t *items = NULL;
    int count = 0;
    if (rat_upgradable(rat, &index, &items, &count, &err) != 0)
    {
        out_error("%s", err.message);
        status = EXIT_FAILED;
    }
    int kept = argc > 0 && status == EXIT_OK ? keep_named(rat, &index, items, count, argc, argv)
                                             : count;
    if (kept < 0)
    {
        status = EXIT_FAILED;
    }
    else
    {
        count = kept;
    }

    if (status == EXIT_OK)
    {
        status = run_upgrades(rat, options, &index, items, count, argc == 0);
    }
    rat_upgradables_free(items, count);
    rat_index_free(&index);
    rat_close(rat);
    return status;
}
