/**
 * @file execute.c
 * @brief Execute commands and pipelines.
 *
 * a pipeline runs as a job: each command in a forked child, in one
 * process group. a builtin in a pipeline or in the background runs in
 * its child too.
 */

#include "execute.h"
#include "builtin.h"
#include "env.h"
#include "jobs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PATH_BUF_SIZE 256

// external: set by main.c after each command
extern int shell_last_exit_code;

/**
 * check if a path contains a slash.
 */
static int has_slash(const char *s)
{
    while (*s)
    {
        if (*s == '/')
            return 1;
        s++;
    }
    return 0;
}

/**
 * search PATH for a command and return the full path.
 * @return 1 if found (result in out_path), 0 if not found.
 */
static int resolve_path(const char *cmd, char *out_path, int out_size)
{
    if (has_slash(cmd))
    {
        strncpy(out_path, cmd, out_size - 1);
        out_path[out_size - 1] = '\0';
        return 1;
    }

    const char *path_var = env_get("PATH");
    if (!path_var || path_var[0] == '\0')
        path_var = "/bin";

    const char *p = path_var;

    while (*p)
    {
        int len = 0;
        while (*p && *p != ':' && len < out_size - 2)
        {
            out_path[len++] = *p;
            p++;
        }
        if (*p == ':')
            p++;

        if (len > 0 && out_path[len - 1] != '/')
            out_path[len++] = '/';

        int cmd_len = strlen(cmd);
        if (len + cmd_len >= out_size)
            continue;

        memcpy(out_path + len, cmd, cmd_len);
        out_path[len + cmd_len] = '\0';

        // try to open to check existence
        int fd = open(out_path, O_RDONLY);
        if (fd >= 0)
        {
            close(fd);
            return 1;
        }
    }

    return 0;
}

/**
 * build the environment for a program from the shell's variables, as
 * "KEY=VALUE" strings. runs in a forked child, so nothing is freed.
 * @return a NULL-terminated array, or NULL if memory ran out.
 */
static char **build_environment(void)
{
    int count = env_count();
    char **envp = malloc((count + 1) * sizeof(char *));
    if (!envp)
        return NULL;

    char key[ENV_KEY_MAX];
    char value[ENV_VAL_MAX];
    int used = 0;
    for (int i = 0; i < count; i++)
    {
        if (env_get_by_index(i, key, value) != 0)
            break;

        int key_len = strlen(key);
        int value_len = strlen(value);
        char *entry = malloc(key_len + value_len + 2);
        if (!entry)
            return NULL;
        memcpy(entry, key, key_len);
        entry[key_len] = '=';
        memcpy(entry + key_len + 1, value, value_len + 1);
        envp[used++] = entry;
    }
    envp[used] = NULL;
    return envp;
}

/**
 * in a forked child: do a command's redirections and run it. never
 * returns.
 * @param stage the command (its words and redirections).
 * @param path the program path (unused for a builtin or an empty command).
 */
static void exec_in_child(pipeline_stage_t *stage, const char *path)
{
    if (!redirections_apply(stage))
        _exit(1);
    if (stage->words.count == 0)
        _exit(0); // only redirections: they are done

    if (builtin_is(stage->words.tokens[0]))
    {
        int status = builtin_call(&stage->words);
        fflush(stdout);
        fflush(stderr);
        _exit(status);
    }

    // one more slot for the ENOEXEC case below
    char *argv[TOKEN_MAX + 2];
    argv[0] = "sh";
    for (int i = 0; i < stage->words.count; i++)
    {
        argv[i + 1] = stage->words.tokens[i];
    }
    argv[stage->words.count + 1] = NULL;

    char **envp = build_environment();
    execve(path, argv + 1, envp);
    if (errno == ENOEXEC)
    {
        // a text file without "#!": run it as a shell script, as POSIX says
        argv[1] = (char *)path;
        execve("/bin/sh", argv, envp);
    }
    fprintf(stderr, "skl: %s: %s\n", path, strerror(errno));
    _exit(errno == ENOENT ? 127 : 126);
}

/**
 * find a command's program, printing an error if there is none. a
 * builtin and an empty command need none.
 * @return 1 if the command can run, 0 if not.
 */
static int resolve_stage(pipeline_stage_t *stage, char *path)
{
    path[0] = '\0';
    if (stage->words.count == 0 || builtin_is(stage->words.tokens[0]))
        return 1;

    const char *cmd = stage->words.tokens[0];
    if (!resolve_path(cmd, path, PATH_BUF_SIZE))
    {
        fprintf(stderr, "skl: %s: command not found\n", cmd);
        return 0;
    }
    return 1;
}

/**
 * execute a pipeline (one or more stages connected by pipes) as a job:
 * every stage runs in a forked child, in one process group per pipeline.
 * the child sets up its own stdin/stdout and execs the program; the
 * shell's own fds never change. a foreground job gets the terminal until
 * it ends or stops; a background job runs on.
 */
void execute_pipeline(pipeline_t *pipeline, int background, const char *command)
{

    pid_t children[PIPELINE_MAX];
    int child_count = 0;
    pid_t pgid = 0;
    int pipe_fds[PIPELINE_MAX - 1][2]; // pipe_fds[i] connects stage i to stage i+1
    int pipe_count = pipeline->count - 1;

    for (int i = 0; i < pipe_count; i++)
    {
        if (pipe(pipe_fds[i]) < 0)
        {
            fprintf(stderr, "skl: cannot make a pipe\n");
            for (int j = 0; j < i; j++)
            {
                close(pipe_fds[j][0]);
                close(pipe_fds[j][1]);
            }
            shell_last_exit_code = 1;
            return;
        }
    }

    // a child must not write the output the shell has buffered again
    fflush(stdout);
    fflush(stderr);
    for (int i = 0; i < pipeline->count; i++)
    {
        pipeline_stage_t *stage = &pipeline->stages[i];
        char path[PATH_BUF_SIZE];

        if (!resolve_stage(stage, path))
            continue;

        pid_t child = fork();
        if (child < 0)
        {
            fprintf(stderr, "skl: cannot start a process\n");
            continue;
        }

        if (child == 0)
        {
            jobs_child_setup(pgid, !background);

            // stdin from the previous stage, stdout to the next one; an
            // explicit redirection in the stage overrides these
            if (i > 0)
                dup2(pipe_fds[i - 1][0], 0);
            if (i < pipe_count)
                dup2(pipe_fds[i][1], 1);

            // the child keeps only its stdio ends, so a reader sees EOF
            // once every writer has exited
            for (int j = 0; j < pipe_count; j++)
            {
                close(pipe_fds[j][0]);
                close(pipe_fds[j][1]);
            }

            exec_in_child(stage, path);
        }

        if (pgid == 0)
            pgid = child;
        if (jobs_enabled())
            setpgid(child, pgid);
        children[child_count++] = child;
    }

    for (int i = 0; i < pipe_count; i++)
    {
        close(pipe_fds[i][0]);
        close(pipe_fds[i][1]);
    }

    if (child_count == 0)
    {
        shell_last_exit_code = 127;
        return;
    }

    job_t *job = jobs_add(pgid, children, child_count, command, !background);
    if (!job)
    {
        fprintf(stderr, "skl: too many jobs\n");
        return;
    }
    if (!background)
        jobs_wait_foreground(job);
}
