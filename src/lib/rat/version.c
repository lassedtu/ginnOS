/**
 * @file version.c
 * @brief librat: the order of versions, with the rules of Debian.
 *
 * a version is a series of parts: a run of characters that are not
 * digits, then a run of digits. rat compares the parts from the left.
 * digit runs compare as numbers ("10" is after "9"). in the other runs,
 * '~' is before everything (also the end), the end is before letters, and
 * letters are before the other characters. so 1.0~rc1 < 1.0 < 1.0a < 1.0.1.
 */

#include "rat.h"

#include <stdbool.h>

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

/** the order of one character of a run that is not digits; 0 at the end */
static int order(char c)
{
    if (c == '~')
    {
        return -1;
    }
    if (c == '\0' || is_digit(c))
    {
        return 0;
    }
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
    {
        return c;
    }
    return c + 256;
}

/** compare two version texts. @return less than 0, 0, or more than 0 */
static int compare_text(const char *a, const char *b)
{
    while (*a || *b)
    {
        while ((*a && !is_digit(*a)) || (*b && !is_digit(*b)))
        {
            int difference = order(*a) - order(*b);
            if (difference != 0)
            {
                return difference;
            }
            a++;
            b++;
        }
        while (*a == '0')
        {
            a++;
        }
        while (*b == '0')
        {
            b++;
        }
        // the longer digit run is the larger number; else the first different digit
        int first = 0;
        while (is_digit(*a) && is_digit(*b))
        {
            if (first == 0)
            {
                first = *a - *b;
            }
            a++;
            b++;
        }
        if (is_digit(*a))
        {
            return 1;
        }
        if (is_digit(*b))
        {
            return -1;
        }
        if (first != 0)
        {
            return first;
        }
    }
    return 0;
}

int rat_version_compare(const char *version_a, long release_a, const char *version_b,
                        long release_b)
{
    int result = compare_text(version_a, version_b);
    if (result == 0)
    {
        result = release_a < release_b ? -1 : release_a > release_b;
    }
    return result < 0 ? -1 : result > 0;
}
