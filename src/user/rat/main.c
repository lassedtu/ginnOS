/**
 * @file main.c
 * @brief rat, the package manager of ginnOS: the options and the table of
 *        commands. librat does the work. (rat is short for Ratatoskr, the
 *        squirrel that carries things up and down Yggdrasil.)
 *
 * usage: rat [--root DIR] COMMAND [ARGUMENTS]
 */

#include "rat_cmd.h"

#include <stdio.h>
#include <string.h>

/** a command of the table */
typedef struct
{
    const char *name;
    command_fn_t run;
    const char *arguments; // for the usage text
    const char *summary;
} command_t;

static const command_t commands[] = {
    {"update", cmd_update, "", "get the package index of the repository"},
    {"search", cmd_search, "[WORD]", "find packages in the index"},
    {"install", cmd_install, "[--force] NAME|FILE.rat...", "install or upgrade packages"},
    {"upgrade", cmd_upgrade, "[-y] [NAME...]", "upgrade installed packages"},
    {"remove", cmd_remove, "[--force] NAME...", "remove installed packages"},
    {"autoremove", cmd_autoremove, "[-y]", "remove the packages that nothing needs"},
    {"list", cmd_list, "", "list the installed packages"},
    {"info", cmd_info, "NAME | FILE.rat", "show the details of a package"},
    {"files", cmd_files, "NAME", "list the files of an installed package"},
    {"owner", cmd_owner, "PATH...", "show which package owns a file"},
    {"verify", cmd_verify, "[NAME...]", "check installed files against the record"},
    {"clean", cmd_clean, "", "remove the downloaded packages"},
};

#define COMMAND_COUNT (int)(sizeof(commands) / sizeof(commands[0]))

static void usage(FILE *out)
{
    fprintf(out, "Usage: rat [--root DIR] COMMAND [ARGUMENTS]\n\nCommands:\n");
    for (int i = 0; i < COMMAND_COUNT; i++)
    {
        char left[64];
        snprintf(left, sizeof(left), "%s %s", commands[i].name, commands[i].arguments);
        fprintf(out, "  %-35s %s\n", left, commands[i].summary);
    }
    fprintf(out, "\nOptions:\n"
                 "  --root DIR   work on the root file system at DIR, not on /\n"
                 "  --force      install, upgrade: replace files that no package owns, and\n"
                 "               install without the packages it needs\n"
                 "               remove: remove a package that other packages need\n"
                 "  --downgrade  install: replace a package with an older version\n"
                 "  -y, --yes    upgrade, autoremove: do not ask before the change\n"
                 "  --help       show this text\n");
}

static const command_t *find_command(const char *name)
{
    for (int i = 0; i < COMMAND_COUNT; i++)
    {
        if (strcmp(commands[i].name, name) == 0)
        {
            return &commands[i];
        }
    }
    return NULL;
}

int main(int argc, char **argv)
{
    options_t options = {.root = "/", .force = false};
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++)
    {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0)
        {
            usage(stdout);
            return EXIT_OK;
        }
        if (strcmp(argv[i], "--root") == 0 && i + 1 < argc)
        {
            options.root = argv[++i];
            continue;
        }
        out_error("unknown option %s (rat --help shows the options)", argv[i]);
        return EXIT_USAGE;
    }
    if (i >= argc)
    {
        usage(stderr);
        return EXIT_USAGE;
    }
    const command_t *command = find_command(argv[i]);
    if (!command)
    {
        out_error("unknown command %s (rat --help shows the commands)", argv[i]);
        return EXIT_USAGE;
    }

    // the arguments of the command, without its options
    char *arguments[argc];
    int count = 0;
    bool options_done = false;
    for (i++; i < argc; i++)
    {
        const char *a = argv[i];
        if (options_done || a[0] != '-' || a[1] == '\0')
        {
            arguments[count++] = argv[i];
        }
        else if (strcmp(a, "--") == 0)
        {
            options_done = true;
        }
        else if ((command->run == cmd_install || command->run == cmd_upgrade ||
                  command->run == cmd_remove) &&
                 (strcmp(a, "--force") == 0 || strcmp(a, "-f") == 0))
        {
            options.force = true;
        }
        else if (command->run == cmd_install && strcmp(a, "--downgrade") == 0)
        {
            options.downgrade = true;
        }
        else if ((command->run == cmd_upgrade || command->run == cmd_autoremove) &&
                 (strcmp(a, "--yes") == 0 || strcmp(a, "-y") == 0))
        {
            options.yes = true;
        }
        else
        {
            out_error("%s: unknown option %s", command->name, a);
            return EXIT_USAGE;
        }
    }
    return command->run(&options, count, arguments);
}
