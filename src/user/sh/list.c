/**
 * @file list.c
 * @brief Run a command line: lists of pipelines joined by ; & && ||.
 *
 * the grammar (a part of POSIX sh):
 *
 *     line      = and_or ((";" | "&") and_or)* [";" | "&"]
 *     and_or    = pipeline (("&&" | "||") pipeline)*
 *     pipeline  = ["!"] command ("|" command)*
 *     command   = (word | redirection)+
 *
 * the whole line is checked before any of it runs, as other shells do.
 * a list that ends with & runs in the background: one pipeline as a job,
 * and a longer list (a && b &) in a forked copy of the shell.
 */

#include "list.h"
#include "builtin.h"
#include "execute.h"
#include "expand.h"
#include "jobs.h"
#include "redir.h"

#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int shell_last_exit_code;
extern bool shell_errexit;

// the text of a token for a message ("newline" at the end of the line)
static const char *token_text(const token_list_t *t, int i)
{
    if (i >= t->count)
    {
        return "newline";
    }
    return t->kinds[i] == TOK_SEMI ? ";" : t->tokens[i];
}

/**
 * check the line against the grammar.
 * @return false (with a message on stderr) on a syntax error.
 */
static bool check_syntax(const token_list_t *t)
{
    bool need_command = false; // after | && || ! a command must follow
    bool in_command = false;   // a word or a redirection since the last operator
    for (int i = 0; i < t->count; i++)
    {
        int kind = t->kinds[i];
        if (kind == TOK_WORD)
        {
            in_command = true;
            need_command = false;
            continue;
        }
        if (kind == TOK_REDIR)
        {
            if (i + 1 >= t->count || t->kinds[i + 1] != TOK_WORD)
            {
                fprintf(stderr, "skl: syntax error: '%s' needs a file\n", t->tokens[i]);
                return false;
            }
            if (strstr(t->tokens[i], "<<"))
            {
                fprintf(stderr, "skl: here-documents (<<) are not supported\n");
                return false;
            }
            i++;
            in_command = true;
            need_command = false;
            continue;
        }
        if (kind == TOK_BANG)
        {
            if (in_command)
            {
                continue; // "a ! b": the ! is a word of a's command
            }
            if (i > 0 && t->kinds[i - 1] == TOK_PIPE)
            {
                fprintf(stderr, "skl: syntax error: '!' only starts a pipeline\n");
                return false;
            }
            need_command = true;
            continue;
        }
        // an operator: | && || ; &
        if (!in_command)
        {
            fprintf(stderr, "skl: syntax error near '%s'\n", token_text(t, i));
            return false;
        }
        in_command = false;
        need_command = kind == TOK_PIPE || kind == TOK_AND || kind == TOK_OR;
    }
    if (need_command)
    {
        fprintf(stderr, "skl: syntax error: the line ends after an operator\n");
        return false;
    }
    return true;
}

/**
 * the text of the tokens start to end, for the job table.
 */
static void describe(const token_list_t *t, int start, int end, bool background, char *out,
                     int size)
{
    int used = 0;
    out[0] = '\0';
    for (int i = start; i < end && used < size - 1; i++)
    {
        used += snprintf(out + used, (size_t)(size - used), i > start ? " %s" : "%s",
                         token_text(t, i));
    }
    if (background && used < size - 3)
    {
        strcpy(out + used, " &");
    }
    for (char *c = out; *c; c++)
    {
        if (*c == LITERAL_DOLLAR)
        {
            *c = '$';
        }
    }
}

/**
 * run a builtin, or a command of only redirections, in the shell. its
 * redirections are undone after it.
 * @return its exit status.
 */
static int run_in_shell(pipeline_stage_t *stage)
{
    int saved[REDIR_MAX];
    int saved_fd[REDIR_MAX];
    int saved_count = 0;

    // output the shell has buffered goes where it was meant to go
    fflush(stdout);
    fflush(stderr);
    for (int i = 0; i < stage->redir_count; i++)
    {
        int fd = stage->redirs[i].fd;
        bool known = false;
        for (int j = 0; j < saved_count; j++)
        {
            known = known || saved_fd[j] == fd;
        }
        if (!known)
        {
            saved_fd[saved_count] = fd;
            saved[saved_count++] = fcntl(fd, F_DUPFD_CLOEXEC, 10); // -1: it was closed
        }
    }

    int status = 1;
    if (redirections_apply(stage))
    {
        status = stage->words.count > 0 ? builtin_call(&stage->words) : 0;
    }

    fflush(stdout);
    fflush(stderr);
    for (int i = saved_count - 1; i >= 0; i--)
    {
        if (saved[i] >= 0)
        {
            dup2(saved[i], saved_fd[i]);
            close(saved[i]);
        }
        else
        {
            close(saved_fd[i]);
        }
    }
    return status;
}

/**
 * run the pipeline in the tokens start to end. sets shell_last_exit_code.
 * @return true if it starts with ! (a failure then does not end the
 *         shell under -e).
 */
static bool run_pipeline(const token_list_t *t, int start, int end, bool background)
{
    bool negate = t->kinds[start] == TOK_BANG;
    if (negate)
    {
        start++;
    }

    static pipeline_t pipeline;
    expand_reset();
    if (!pipeline_parse(t, start, end, &pipeline) || !pipeline_expand(&pipeline))
    {
        shell_last_exit_code = 2;
        return negate;
    }

    pipeline_stage_t *first = &pipeline.stages[0];
    bool alone = pipeline.count == 1 && !background;
    if (alone && (first->words.count == 0 || builtin_is(first->words.tokens[0])))
    {
        shell_last_exit_code = run_in_shell(first);
    }
    else
    {
        char command[JOB_COMMAND_MAX];
        describe(t, start, end, background, command, sizeof(command));
        execute_pipeline(&pipeline, background, command);
    }

    if (negate && !background)
    {
        shell_last_exit_code = shell_last_exit_code == 0 ? 1 : 0;
    }
    return negate;
}

/**
 * the end of the pipeline that starts at start (the next && or ||, or end).
 */
static int pipeline_end(const token_list_t *t, int start, int end)
{
    int i = start;
    while (i < end && t->kinds[i] != TOK_AND && t->kinds[i] != TOK_OR)
    {
        i++;
    }
    return i;
}

static void run_and_or(const token_list_t *t, int start, int end);

/**
 * run a list of more than one pipeline (a && b) in the background, in a
 * forked copy of the shell.
 */
static void run_in_background_shell(const token_list_t *t, int start, int end)
{
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0)
    {
        fprintf(stderr, "skl: cannot start a process\n");
        shell_last_exit_code = 1;
        return;
    }
    if (pid == 0)
    {
        jobs_child_setup(0, 0);
        jobs_subshell();
        run_and_or(t, start, end);
        fflush(stdout);
        fflush(stderr);
        _exit(shell_last_exit_code);
    }
    if (jobs_enabled())
    {
        setpgid(pid, pid);
    }
    char command[JOB_COMMAND_MAX];
    describe(t, start, end, true, command, sizeof(command));
    if (!jobs_add(pid, &pid, 1, command, 0))
    {
        fprintf(stderr, "skl: too many jobs\n");
    }
    shell_last_exit_code = 0;
}

/**
 * run pipelines joined by && and || in the tokens start to end. a
 * pipeline after && runs if the last status is 0, after || if it is not.
 * under -e, the shell ends when the last pipeline fails; a pipeline
 * before && or || can fail, as in POSIX.
 */
static void run_and_or(const token_list_t *t, int start, int end)
{
    int i = start;
    while (i < end)
    {
        int stop = pipeline_end(t, i, end);
        bool negated = run_pipeline(t, i, stop, false);
        if (stop >= end && shell_errexit && !negated && shell_last_exit_code != 0)
        {
            fflush(stdout);
            exit(shell_last_exit_code);
        }
        // skip the pipelines that must not run; the status stays
        while (stop < end)
        {
            bool ok = shell_last_exit_code == 0;
            bool run_next = t->kinds[stop] == TOK_AND ? ok : !ok;
            i = stop + 1;
            if (run_next)
            {
                break;
            }
            stop = pipeline_end(t, i, end);
        }
        if (stop >= end)
        {
            break;
        }
    }
}

/**
 * run a list that ends with &.
 */
static void run_background(const token_list_t *t, int start, int end)
{
    if (pipeline_end(t, start, end) == end)
    {
        run_pipeline(t, start, end, true);
        shell_last_exit_code = 0;
    }
    else
    {
        run_in_background_shell(t, start, end);
    }
}

void list_run(const token_list_t *t)
{
    if (!check_syntax(t))
    {
        shell_last_exit_code = 2;
        return;
    }
    int i = 0;
    while (i < t->count)
    {
        int end = i;
        while (end < t->count && t->kinds[end] != TOK_SEMI && t->kinds[end] != TOK_AMP)
        {
            end++;
        }
        if (end < t->count && t->kinds[end] == TOK_AMP)
        {
            run_background(t, i, end);
        }
        else if (end > i)
        {
            run_and_or(t, i, end);
        }
        i = end + 1;
    }
}
