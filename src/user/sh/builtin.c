/**
 * @file builtin.c
 * @brief Built-in shell commands.
 *
 * the commands that the shell runs itself, such as cd and exit. each
 * returns its exit status.
 */

#include "builtin.h"
#include "expand.h"
#include "history.h"
#include "env.h"
#include "jobs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

// forward declarations for builtin table (used by 'which')
typedef struct
{
    const char *name;
    int (*fn)(token_list_t *tokens);
} builtin_entry_t;

static builtin_entry_t builtins[];

extern int shell_last_exit_code;
extern bool shell_errexit;

static int builtin_cd(token_list_t *tokens)
{
    const char *path;

    if (tokens->count < 2)
    {
        path = env_get("HOME");
        if (!path)
        {
            path = "/";
        }
    }
    else
    {
        path = tokens->tokens[1];
    }

    if (chdir(path) < 0)
    {
        fprintf(stderr, "cd: %s: %s\n", path, strerror(errno));
        return 1;
    }
    return 0;
}

static int builtin_exit(token_list_t *tokens)
{
    // without an argument, the status of the last command
    int code = shell_last_exit_code;
    if (tokens->count >= 2)
    {
        code = atoi(tokens->tokens[1]);
    }
    exit(code);
}

static int builtin_history(token_list_t *tokens)
{
    (void)tokens;
    int count = history_count();

    for (int i = 0; i < count; i++)
    {
        const char *entry = history_get(i);
        if (entry)
            printf(" %d  %s\n", i + 1, entry);
    }

    return 0;
}

static int builtin_export(token_list_t *tokens)
{
    if (tokens->count < 2)
    {
        // no args: print all variables (same as env)
        char key[ENV_KEY_MAX];
        char val[ENV_VAL_MAX];
        int count = env_count();

        for (int i = 0; i < count; i++)
        {
            if (env_get_by_index(i, key, val) == 0)
                printf("export %s=\"%s\"\n", key, val);
        }
        return 0;
    }

    // parse each argument as KEY=VALUE or KEY
    for (int i = 1; i < tokens->count; i++)
    {
        char *arg = tokens->tokens[i];
        char *eq = strchr(arg, '=');

        if (eq)
        {
            // KEY=VALUE
            *eq = '\0';
            env_set(arg, eq + 1);
            *eq = '='; // restore in case token is reused
        }
        else
        {
            // KEY with no value. set to empty string
            env_set(arg, "");
        }
    }

    return 0;
}

static int builtin_unset(token_list_t *tokens)
{
    if (tokens->count < 2)
    {
        fprintf(stderr, "unset: usage: unset <name> [name...]\n");
        return 2;
    }

    for (int i = 1; i < tokens->count; i++)
        env_unset(tokens->tokens[i]);

    return 0;
}

static int builtin_env(token_list_t *tokens)
{
    (void)tokens;
    char key[ENV_KEY_MAX];
    char val[ENV_VAL_MAX];
    int count = env_count();

    for (int i = 0; i < count; i++)
    {
        if (env_get_by_index(i, key, val) == 0)
            printf("%s=%s\n", key, val);
    }

    return 0;
}

static int builtin_printenv(token_list_t *tokens)
{
    int status = 0;
    if (tokens->count < 2)
    {
        // no args: same as env
        char key[ENV_KEY_MAX];
        char val[ENV_VAL_MAX];
        int count = env_count();

        for (int i = 0; i < count; i++)
        {
            if (env_get_by_index(i, key, val) == 0)
                printf("%s=%s\n", key, val);
        }
    }
    else
    {
        // print specific variables
        for (int i = 1; i < tokens->count; i++)
        {
            const char *val = env_get(tokens->tokens[i]);
            if (val)
            {
                printf("%s\n", val);
            }
            else
            {
                status = 1;
            }
        }
    }

    return status;
}

static int builtin_which(token_list_t *tokens)
{
    if (tokens->count < 2)
    {
        fprintf(stderr, "which: usage: which <command> [command...]\n");
        return 2;
    }
    int status = 0;

    const char *path_var = env_get("PATH");
    if (!path_var || path_var[0] == '\0')
        path_var = "/bin";

    for (int i = 1; i < tokens->count; i++)
    {
        const char *cmd = tokens->tokens[i];
        int found = 0;

        // check if it's a builtin
        for (int b = 0; builtins[b].name; b++)
        {
            if (strcmp(cmd, builtins[b].name) == 0)
            {
                printf("%s: shell built-in command\n", cmd);
                found = 1;
                break;
            }
        }

        if (found)
            continue;

        // search PATH
        const char *p = path_var;
        char full_path[256];

        while (*p)
        {
            int len = 0;
            while (*p && *p != ':' && len < 250)
            {
                full_path[len++] = *p;
                p++;
            }
            if (*p == ':')
                p++;

            if (len > 0 && full_path[len - 1] != '/')
                full_path[len++] = '/';

            int cmd_len = strlen(cmd);
            if (len + cmd_len >= 256)
                continue;

            memcpy(full_path + len, cmd, cmd_len);
            full_path[len + cmd_len] = '\0';

            // try to open the file to check if it exists
            int fd = open(full_path, O_RDONLY);
            if (fd >= 0)
            {
                close(fd);
                printf("%s\n", full_path);
                found = 1;
                break;
            }
        }

        if (!found)
        {
            fprintf(stderr, "%s not found\n", cmd);
            status = 1;
        }
    }

    return status;
}

static int builtin_shift(token_list_t *tokens)
{
    int n = tokens->count >= 2 ? atoi(tokens->tokens[1]) : 1;
    if (params_shift(n) < 0)
    {
        fprintf(stderr, "shift: cannot shift %s\n", tokens->count >= 2 ? tokens->tokens[1] : "1");
        return 1;
    }
    return 0;
}

static int builtin_set(token_list_t *tokens)
{
    for (int i = 1; i < tokens->count; i++)
    {
        const char *arg = tokens->tokens[i];
        if (strcmp(arg, "-e") == 0)
        {
            shell_errexit = true;
        }
        else if (strcmp(arg, "+e") == 0)
        {
            shell_errexit = false;
        }
        else
        {
            fprintf(stderr, "set: %s: unknown option (supported: -e, +e)\n", arg);
            return 2;
        }
    }
    return 0;
}

static int builtin_jobs(token_list_t *tokens)
{
    shell_last_exit_code = 0;
    jobs_builtin_jobs(tokens->count, tokens->tokens);
    return shell_last_exit_code;
}

static int builtin_fg(token_list_t *tokens)
{
    shell_last_exit_code = 0;
    jobs_builtin_fg(tokens->count, tokens->tokens);
    return shell_last_exit_code;
}

static int builtin_bg(token_list_t *tokens)
{
    shell_last_exit_code = 0;
    jobs_builtin_bg(tokens->count, tokens->tokens);
    return shell_last_exit_code;
}

static int builtin_kill(token_list_t *tokens)
{
    shell_last_exit_code = 0;
    jobs_builtin_kill(tokens->count, tokens->tokens);
    return shell_last_exit_code;
}

// table of built-in commands
static builtin_entry_t builtins[] = {
    {"jobs", builtin_jobs},
    {"fg", builtin_fg},
    {"bg", builtin_bg},
    {"kill", builtin_kill},
    {"cd", builtin_cd},
    {"exit", builtin_exit},
    {"history", builtin_history},
    {"export", builtin_export},
    {"unset", builtin_unset},
    {"env", builtin_env},
    {"printenv", builtin_printenv},
    {"which", builtin_which},
    {"shift", builtin_shift},
    {"set", builtin_set},
    {0, 0},
};

/**
 * the builtin with this name, or NULL.
 */
static const builtin_entry_t *find(const char *name)
{
    for (int i = 0; builtins[i].name; i++)
    {
        if (strcmp(name, builtins[i].name) == 0)
        {
            return &builtins[i];
        }
    }
    return NULL;
}

bool builtin_is(const char *name)
{
    return find(name) != NULL;
}

int builtin_call(token_list_t *words)
{
    const builtin_entry_t *b = find(words->tokens[0]);
    return b ? b->fn(words) : 127;
}
