/**
 * @file expand.c
 * @brief Variable expansion for shell words.
 *
 * a word gets its variables replaced: $NAME and ${NAME} (the environment),
 * $? (the last exit status), $$ (the shell's pid), $! (the pid of the
 * last background job), and the parameters of a script: $0 to $9, ${10},
 * $# (how many), $* and $@ (all of them). a $ in single quotes or after a
 * backslash comes from the tokenizer as LITERAL_DOLLAR and stays a $.
 */

#include "expand.h"
#include "env.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int shell_last_exit_code;
extern int shell_last_background_pid;

// the expanded words of one command, one after the other
#define EXPAND_MAX 16384
static char expand_buf[EXPAND_MAX];
static int expand_used;

// the script's name ($0) and its parameters ($1...)
static char *param_name = "sh";
static char **params;
static int param_count;

typedef struct
{
    char *out;
    int length;
    int room;
    bool full; // the result did not fit
} output_t;

static void put(output_t *o, const char *text, int len)
{
    if (o->length + len >= o->room)
    {
        o->full = true;
        return;
    }
    memcpy(o->out + o->length, text, (size_t)len);
    o->length += len;
}

static void put_number(output_t *o, int value)
{
    char text[16];
    int len = snprintf(text, sizeof(text), "%d", value);
    put(o, text, len);
}

static bool is_name_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_';
}

/**
 * put the value of the variable name (length len) into the output.
 */
static void put_variable(output_t *o, const char *name, int len)
{
    char key[ENV_KEY_MAX];
    if (len >= ENV_KEY_MAX)
    {
        return; // no variable has a name this long
    }
    memcpy(key, name, (size_t)len);
    key[len] = '\0';
    const char *value = env_get(key);
    if (value)
    {
        put(o, value, (int)strlen(value));
    }
}

/**
 * put all the parameters, with a space between them.
 */
static void put_all_params(output_t *o)
{
    for (int i = 0; i < param_count; i++)
    {
        if (i > 0)
        {
            put(o, " ", 1);
        }
        put(o, params[i], (int)strlen(params[i]));
    }
}

/**
 * put the parameter n ($0 is the name).
 */
static void put_param(output_t *o, int n)
{
    if (n == 0)
    {
        put(o, param_name, (int)strlen(param_name));
    }
    else if (n <= param_count)
    {
        put(o, params[n - 1], (int)strlen(params[n - 1]));
    }
}

/**
 * true if the name (length len) has only digits.
 */
static bool all_digits(const char *name, int len)
{
    for (int i = 0; i < len; i++)
    {
        if (name[i] < '0' || name[i] > '9')
        {
            return false;
        }
    }
    return len > 0;
}

/**
 * expand one $ reference at in (after the $).
 * @return where the input continues.
 */
static const char *expand_reference(output_t *o, const char *in)
{
    if (*in == '?')
    {
        put_number(o, shell_last_exit_code);
        return in + 1;
    }
    if (*in == '$')
    {
        put_number(o, getpid());
        return in + 1;
    }
    if (*in == '#')
    {
        put_number(o, param_count);
        return in + 1;
    }
    if (*in == '*' || *in == '@')
    {
        put_all_params(o);
        return in + 1;
    }
    if (*in >= '0' && *in <= '9')
    {
        put_param(o, *in - '0'); // $10 is $1 and a 0, as in POSIX
        return in + 1;
    }
    if (*in == '!')
    {
        if (shell_last_background_pid > 0)
        {
            put_number(o, shell_last_background_pid);
        }
        return in + 1;
    }
    if (*in == '{')
    {
        const char *end = strchr(in, '}');
        if (!end)
        {
            put(o, "${", 2); // not a reference: keep it as it is
            return in + 1;
        }
        int len = (int)(end - in - 1);
        if (all_digits(in + 1, len))
        {
            put_param(o, len > 4 ? -1 : atoi(in + 1));
        }
        else
        {
            put_variable(o, in + 1, len);
        }
        return end + 1;
    }
    if (is_name_char(*in))
    {
        const char *start = in;
        while (is_name_char(*in))
        {
            in++;
        }
        put_variable(o, start, (int)(in - start));
        return in;
    }
    put(o, "$", 1); // a $ alone is a $
    return in;
}

void params_set(char *name, int count, char **args)
{
    param_name = name;
    param_count = count;
    params = args;
}

int params_shift(int n)
{
    if (n < 0 || n > param_count)
    {
        return -1;
    }
    params += n;
    param_count -= n;
    return 0;
}

int params_count(void)
{
    return param_count;
}

char *params_get(int n)
{
    return n >= 1 && n <= param_count ? params[n - 1] : NULL;
}

void expand_reset(void)
{
    expand_used = 0;
}

char *expand_word(char *word)
{
    if (!strchr(word, '$') && !strchr(word, LITERAL_DOLLAR))
    {
        return word;
    }
    output_t o = {expand_buf + expand_used, 0, EXPAND_MAX - expand_used, false};
    const char *in = word;
    while (*in && !o.full)
    {
        if (*in == '$')
        {
            in = expand_reference(&o, in + 1);
        }
        else
        {
            put(&o, *in == LITERAL_DOLLAR ? "$" : in, 1);
            in++;
        }
    }
    if (o.full)
    {
        return NULL;
    }
    o.out[o.length] = '\0';
    expand_used += o.length + 1;
    return o.out;
}
