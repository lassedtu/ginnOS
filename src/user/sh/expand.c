/**
 * @file expand.c
 * @brief Variable expansion for shell words.
 *
 * a word gets its variables replaced: $NAME and ${NAME} (the environment),
 * $? (the last exit status), $$ (the shell's pid) and $! (the pid of the
 * last background job). it runs after the quotes are removed, so $ in
 * single quotes is replaced too (a known gap, shell-plan.md S2).
 */

#include "expand.h"
#include "env.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

extern int shell_last_exit_code;
extern int shell_last_background_pid;

// the expanded words of one command, one after the other
#define EXPAND_MAX 16384
static char expand_buf[EXPAND_MAX];
static int expand_used;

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
        put_variable(o, in + 1, (int)(end - in - 1));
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

void expand_reset(void)
{
    expand_used = 0;
}

char *expand_word(char *word)
{
    if (!strchr(word, '$'))
    {
        return word;
    }
    output_t o = {expand_buf + expand_used, 0, EXPAND_MAX - expand_used, false};
    const char *in = word;
    while (*in && !o.full)
    {
        const char *dollar = strchr(in, '$');
        int plain = dollar ? (int)(dollar - in) : (int)strlen(in);
        put(&o, in, plain);
        in += plain;
        if (*in == '$')
        {
            in = expand_reference(&o, in + 1);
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
