/**
 * @file main.c
 * @brief skl, the ginnOS shell: start-up and the read-run loop.
 *
 * usage: sh [-e] -c command [name [arg...]]   run one command line
 *        sh [-e] file [arg...]                run a script
 *        sh [-e] [-s] [arg...]                read commands from stdin
 *
 * with no file and a terminal on stdin, the shell is interactive: it has
 * a prompt, line editing, history and job control. -e ends the shell when
 * a command fails (see set -e).
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sh.h"
#include "env.h"
#include "expand.h"
#include "history.h"
#include "jobs.h"
#include "line.h"
#include "list.h"
#include "tokenizer.h"

#define CWD_MAX 256

static char input_buf[LINE_MAX];
static char cwd_buf[CWD_MAX];

// the shell's state that the other parts share
int shell_last_exit_code = 0;
int shell_last_background_pid = 0; // $!
bool shell_errexit = false;        // set -e

// true while the prompt asks for the rest of a command ("> ")
static bool continuing;

int format_prompt(char *buf, int size)
{
    if (continuing)
    {
        return snprintf(buf, (size_t)size, "> ");
    }
    if (!getcwd(cwd_buf, sizeof(cwd_buf)))
    {
        strcpy(cwd_buf, "?");
    }
    int len = snprintf(buf, (size_t)size, "skl:%s $ ", cwd_buf);
    if (len >= size)
    {
        len = size - 1; // truncated
    }
    return len;
}

/**
 * write the prompt and tell the line editor how wide it is.
 */
static void print_prompt(void)
{
    char prompt[PROMPT_MAX];
    int len = format_prompt(prompt, sizeof(prompt));
    if (len > 0)
    {
        write(1, prompt, (size_t)len);
    }
    line_set_prompt_len(len);
}

/**
 * run one command line.
 */
static void run_line(char *line)
{
    static token_list_t tokens;
    tokenize(line, &tokens);
    list_run(&tokens);
}

/**
 * true if the line continues on the next line: it ends with a backslash
 * (which is removed) or with | && ||. len is the line's length; it
 * changes when the line does.
 */
static bool needs_more(char *line, int *len)
{
    int slashes = 0;
    while (slashes < *len && line[*len - 1 - slashes] == '\\')
    {
        slashes++;
    }
    if (slashes % 2 == 1)
    {
        line[--*len] = '\0';
        return true;
    }

    static token_list_t tokens;
    tokenize(line, &tokens);
    if (tokens.count == 0)
    {
        return false;
    }
    int last = tokens.kinds[tokens.count - 1];
    if ((last == TOK_PIPE || last == TOK_AND || last == TOK_OR) && *len < LINE_MAX - 1)
    {
        line[(*len)++] = ' ';
        line[*len] = '\0';
        return true;
    }
    return false;
}

/**
 * read one line from fd into buf, without its newline. stdin is read one
 * byte at a time, so the commands of the script get the rest of it.
 * @return the line's length, -1 at the end of the input, or -2 if the
 *         line does not fit (the rest of it is skipped).
 */
static int read_line(int fd, char *buf, int size)
{
    static char data[512];
    static int data_len;
    static int data_pos;

    int len = 0;
    bool any = false;
    bool too_long = false;
    for (;;)
    {
        char c;
        if (fd != 0 && data_pos < data_len)
        {
            c = data[data_pos++];
        }
        else if (fd != 0)
        {
            data_len = (int)read(fd, data, sizeof(data));
            data_pos = 0;
            if (data_len <= 0)
            {
                break;
            }
            continue;
        }
        else if (read(fd, &c, 1) != 1)
        {
            break;
        }
        any = true;
        if (c == '\n')
        {
            break;
        }
        if (len < size - 1)
        {
            buf[len++] = c;
        }
        else
        {
            too_long = true;
        }
    }
    buf[len] = '\0';
    if (too_long)
    {
        return -2;
    }
    return any ? len : -1;
}

/**
 * run the commands from fd until the end of the input.
 * @param name the script's name, for messages.
 * @return the exit status of the last command.
 */
static int run_script(int fd, const char *name)
{
    int line_number = 0;
    for (;;)
    {
        int len = read_line(fd, input_buf, sizeof(input_buf));
        line_number++;
        if (len == -1)
        {
            break;
        }
        while (len >= 0 && needs_more(input_buf, &len))
        {
            int more = read_line(fd, input_buf + len, (int)sizeof(input_buf) - len);
            line_number++;
            if (more < 0)
            {
                len = more == -2 ? -2 : len;
                break;
            }
            len += more;
        }
        if (len == -2)
        {
            fprintf(stderr, "skl: %s: line %d is too long\n", name, line_number);
            shell_last_exit_code = 2;
            continue;
        }
        run_line(input_buf);
    }
    return shell_last_exit_code;
}

/**
 * the interactive loop: prompt, line editing, history and job control.
 */
static void run_interactive(void)
{
    line_init();
    history_init();
    jobs_init();

    while (1)
    {
        // say which background jobs ended or stopped since the last prompt
        jobs_report();

        continuing = false;
        print_prompt();
        int len = line_read(input_buf, sizeof(input_buf));
        if (len < 0)
        {
            // Ctrl+D on empty line: exit
            printf("\n");
            break;
        }

        // a line that ends with \ or an operator: read the rest
        while (needs_more(input_buf, &len))
        {
            continuing = true;
            print_prompt();
            int more = line_read(input_buf + len, (int)sizeof(input_buf) - len);
            if (more < 0)
            {
                break;
            }
            len += more;
        }
        if (len == 0)
        {
            continue;
        }

        // add to history before executing
        history_add(input_buf);
        run_line(input_buf);
    }
}

/**
 * copy the environment the shell was started with into its own, then
 * give PATH and HOME where it had none.
 */
static void import_environment(void)
{
    env_init();
    for (char **e = environ; e && *e; e++)
    {
        const char *eq = strchr(*e, '=');
        if (!eq || eq == *e || eq - *e >= ENV_KEY_MAX || strlen(eq + 1) >= ENV_VAL_MAX)
        {
            continue;
        }
        char key[ENV_KEY_MAX];
        memcpy(key, *e, (size_t)(eq - *e));
        key[eq - *e] = '\0';
        env_set(key, eq + 1);
    }
    if (!env_get("PATH"))
    {
        env_set("PATH", "/bin");
    }
    if (!env_get("HOME"))
    {
        env_set("HOME", "/");
    }
}

int main(int argc, char **argv)
{
    bool command_mode = false;
    bool stdin_mode = false;
    int i = 1;
    for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1]; i++)
    {
        if (strcmp(argv[i], "--") == 0)
        {
            i++;
            break;
        }
        for (const char *o = argv[i] + 1; *o; o++)
        {
            if (*o == 'c')
            {
                command_mode = true;
            }
            else if (*o == 's')
            {
                stdin_mode = true;
            }
            else if (*o == 'e')
            {
                shell_errexit = argv[i][0] == '-';
            }
            else
            {
                fprintf(stderr, "skl: -%c: unknown option\n", *o);
                fprintf(stderr, "usage: sh [-e] [-c command | file | -s] [arg...]\n");
                return 2;
            }
        }
    }

    import_environment();

    if (command_mode)
    {
        if (i >= argc)
        {
            fprintf(stderr, "skl: -c needs a command\n");
            return 2;
        }
        char *command = argv[i++];
        char *name = i < argc ? argv[i++] : argv[0];
        params_set(name, argc - i, argv + i);
        if (strlen(command) >= sizeof(input_buf))
        {
            fprintf(stderr, "skl: the command is too long\n");
            return 2;
        }
        strcpy(input_buf, command);
        run_line(input_buf);
        return shell_last_exit_code;
    }

    if (!stdin_mode && i < argc)
    {
        char *script = argv[i++];
        params_set(script, argc - i, argv + i);
        int fd = open(script, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
        {
            fprintf(stderr, "skl: %s: %s\n", script, strerror(errno));
            return 127;
        }
        return run_script(fd, script);
    }

    params_set(argv[0], argc - i, argv + i);
    if (!isatty(0))
    {
        return run_script(0, "stdin");
    }
    run_interactive();
    return 0;
}
