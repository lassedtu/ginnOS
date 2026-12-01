/**
 * @file redir.c
 * @brief A pipeline and the redirections of its commands (see redir.h).
 */

#include "redir.h"
#include "expand.h"

#include <errno.h>
#include <stdbool.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/**
 * read a redirection token ("2>>", "<&", ">") into r.
 */
static void parse_redirection(const char *op, char *target, redir_t *r)
{
    int fd = -1;
    while (*op >= '0' && *op <= '9')
    {
        fd = (fd < 0 ? 0 : fd * 10) + (*op - '0');
        op++;
    }
    bool input = op[0] == '<';
    if (fd < 0)
    {
        fd = input ? 0 : 1;
    }
    r->fd = fd;
    r->target = target;
    if (op[1] == '&')
    {
        r->type = strcmp(target, "-") == 0 ? REDIR_CLOSE : REDIR_DUP;
    }
    else if (op[1] == '>')
    {
        r->type = REDIR_APPEND;
    }
    else
    {
        r->type = input ? REDIR_IN : REDIR_OUT;
    }
}

bool pipeline_parse(const token_list_t *tokens, int start, int end, pipeline_t *pipeline)
{
    pipeline->count = 1;
    pipeline_stage_t *stage = &pipeline->stages[0];
    stage->words.count = 0;
    stage->redir_count = 0;

    for (int i = start; i < end; i++)
    {
        int kind = tokens->kinds[i];
        if (kind == TOK_PIPE)
        {
            if (pipeline->count == PIPELINE_MAX)
            {
                fprintf(stderr, "skl: a pipeline can have at most %d commands\n", PIPELINE_MAX);
                return false;
            }
            stage = &pipeline->stages[pipeline->count++];
            stage->words.count = 0;
            stage->redir_count = 0;
        }
        else if (kind == TOK_REDIR)
        {
            if (stage->redir_count == REDIR_MAX)
            {
                fprintf(stderr, "skl: a command can have at most %d redirections\n", REDIR_MAX);
                return false;
            }
            // the syntax check makes sure a word follows
            parse_redirection(tokens->tokens[i], tokens->tokens[i + 1],
                              &stage->redirs[stage->redir_count++]);
            i++;
        }
        else
        {
            token_list_t *words = &stage->words;
            words->kinds[words->count] = TOK_WORD;
            words->tokens[words->count++] = tokens->tokens[i];
        }
    }
    return true;
}

/**
 * expand the words of a command. the word $@ alone becomes one word for
 * each parameter (none when there are no parameters).
 */
static bool expand_words(token_list_t *words)
{
    static token_list_t out;
    out.count = 0;
    for (int i = 0; i < words->count; i++)
    {
        if (strcmp(words->tokens[i], "$@") == 0)
        {
            int count = params_count();
            if (out.count + count > TOKEN_MAX)
            {
                fprintf(stderr, "skl: the command has too many words\n");
                return false;
            }
            for (int p = 1; p <= count; p++)
            {
                out.kinds[out.count] = TOK_WORD;
                out.tokens[out.count++] = params_get(p);
            }
            continue;
        }
        char *word = expand_word(words->tokens[i]);
        if (!word)
        {
            fprintf(stderr, "skl: the command is too long after its variables\n");
            return false;
        }
        out.kinds[out.count] = TOK_WORD;
        out.tokens[out.count++] = word;
    }
    *words = out;
    return true;
}

bool pipeline_expand(pipeline_t *pipeline)
{
    for (int s = 0; s < pipeline->count; s++)
    {
        pipeline_stage_t *stage = &pipeline->stages[s];
        if (!expand_words(&stage->words))
        {
            return false;
        }
        for (int i = 0; i < stage->redir_count; i++)
        {
            stage->redirs[i].target = expand_word(stage->redirs[i].target);
            if (!stage->redirs[i].target)
            {
                fprintf(stderr, "skl: the command is too long after its variables\n");
                return false;
            }
        }
    }
    return true;
}

/**
 * open a file for a redirection and put it at r->fd.
 */
static bool redirect_file(const redir_t *r)
{
    int flags = O_RDONLY;
    if (r->type == REDIR_OUT)
    {
        flags = O_WRONLY | O_CREAT | O_TRUNC;
    }
    else if (r->type == REDIR_APPEND)
    {
        flags = O_WRONLY | O_CREAT | O_APPEND;
    }
    int fd = open(r->target, flags, 0644);
    if (fd < 0)
    {
        fprintf(stderr, "skl: %s: %s\n", r->target, strerror(errno));
        return false;
    }
    if (fd != r->fd)
    {
        dup2(fd, r->fd);
        close(fd);
    }
    return true;
}

/**
 * n>&m: n becomes a copy of m.
 */
static bool redirect_dup(const redir_t *r)
{
    char *end;
    long from = strtol(r->target, &end, 10);
    if (end == r->target || *end != '\0' || from < 0 || fcntl((int)from, F_GETFD) < 0)
    {
        fprintf(stderr, "skl: %s: bad file descriptor\n", r->target);
        return false;
    }
    if ((int)from != r->fd)
    {
        dup2((int)from, r->fd);
    }
    return true;
}

bool redirections_apply(const pipeline_stage_t *stage)
{
    for (int i = 0; i < stage->redir_count; i++)
    {
        const redir_t *r = &stage->redirs[i];
        bool ok = true;
        switch (r->type)
        {
        case REDIR_DUP:
            ok = redirect_dup(r);
            break;
        case REDIR_CLOSE:
            close(r->fd);
            break;
        default:
            ok = redirect_file(r);
            break;
        }
        if (!ok)
        {
            return false;
        }
    }
    return true;
}
