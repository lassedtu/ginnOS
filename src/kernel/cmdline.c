/**
 * @file cmdline.c
 * @brief the kernel command line (cmdline.h).
 */

#include "kernel/cmdline.h"

#include "common/string.h"
#include "kernel/klog/klog.h"
#include "kernel/memory/phys.h"

#define CMDLINE_MAX 256

static char line[CMDLINE_MAX];

void cmdline_init(const boot_info_t *boot)
{
    line[0] = '\0';
    if (boot->cmdline_addr == 0)
    {
        return;
    }

    const char *source = phys_to_virt(boot->cmdline_addr);
    size_t length = 0;
    while (length < CMDLINE_MAX - 1 && source[length] != '\0')
    {
        line[length] = source[length];
        length++;
    }
    line[length] = '\0';

    if (length > 0)
    {
        KLOG_INFO("kernel: command line \"%s\"", line);
    }
}

/**
 * find the next word of the line.
 * @param cursor the position to start at; it moves past the word.
 * @param length receives the length of the word.
 * @return the start of the word, or NULL at the end of the line.
 */
static const char *next_word(const char **cursor, size_t *length)
{
    const char *start = *cursor;
    while (*start == ' ')
    {
        start++;
    }
    if (*start == '\0')
    {
        return NULL;
    }

    const char *end = start;
    while (*end != '\0' && *end != ' ')
    {
        end++;
    }
    *cursor = end;
    *length = (size_t)(end - start);
    return start;
}

bool cmdline_has(const char *flag)
{
    size_t flag_length = strlen(flag);
    const char *cursor = line;
    size_t length;
    for (const char *word = next_word(&cursor, &length); word;
         word = next_word(&cursor, &length))
    {
        if (length == flag_length && strncmp(word, flag, length) == 0)
        {
            return true;
        }
    }
    return false;
}

bool cmdline_get_uint(const char *key, uint32_t *value)
{
    size_t key_length = strlen(key);
    const char *cursor = line;
    size_t length;
    for (const char *word = next_word(&cursor, &length); word;
         word = next_word(&cursor, &length))
    {
        if (length <= key_length + 1 || strncmp(word, key, key_length) != 0 ||
            word[key_length] != '=')
        {
            continue;
        }

        uint32_t number = 0;
        for (size_t i = key_length + 1; i < length; i++)
        {
            if (word[i] < '0' || word[i] > '9' || number > 100000000u)
            {
                return false;
            }
            number = number * 10 + (uint32_t)(word[i] - '0');
        }
        *value = number;
        return true;
    }
    return false;
}
