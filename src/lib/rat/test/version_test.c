/**
 * @file version_test.c
 * @brief the rat tests: the order of versions, with a table of pairs.
 */

#include "hosttest.h"
#include "testutil.h"

#include <stdio.h>

/** two versions and the result of rat_version_compare(a, b) */
typedef struct
{
    const char *a;
    long release_a;
    const char *b;
    long release_b;
    int result;
} version_pair_t;

static const version_pair_t PAIRS[] = {
    {"1.0", 1, "1.0", 1, 0},
    {"1.0", 1, "1.0", 2, -1},
    {"1.0", 10, "1.0", 9, 1},
    {"1.0", 9, "1.1", 1, -1},
    {"1.9", 1, "1.10", 1, -1},
    {"1.10", 1, "1.9", 1, 1},
    {"1.01", 1, "1.1", 1, 0},
    {"1.0", 1, "1.0.1", 1, -1},
    {"1.0~rc1", 1, "1.0", 1, -1},
    {"1.0~rc1", 1, "1.0~rc2", 1, -1},
    {"1.0~~", 1, "1.0~", 1, -1},
    {"1.0~", 1, "1.0", 1, -1},
    {"1.0", 1, "1.0a", 1, -1},
    {"1.0a", 1, "1.0b", 1, -1},
    {"1.0a", 1, "1.0+", 1, -1},
    {"1.0+", 1, "1.0.", 1, -1},
    {"1.0Z", 1, "1.0a", 1, -1},
    {"1.0_1", 1, "1.0+1", 1, 1},
    {"2", 1, "10", 1, -1},
    {"5.4.9", 1, "5.4.10", 1, -1},
    {"3.6.8", 1, "3.6.8", 2, -1},
    {"20261201", 1, "20261130", 1, 1},
    {"99999999999999999999", 1, "99999999999999999998", 1, 1},
    {"1.0", 1, "1.0rc1", 1, -1},
};

void test_versions(void)
{
    for (size_t i = 0; i < sizeof(PAIRS) / sizeof(PAIRS[0]); i++)
    {
        const version_pair_t *p = &PAIRS[i];
        int forward = rat_version_compare(p->a, p->release_a, p->b, p->release_b);
        int backward = rat_version_compare(p->b, p->release_b, p->a, p->release_a);
        if (forward != p->result || backward != -p->result)
        {
            printf("  %s-%ld against %s-%ld: %d and %d, not %d\n", p->a, p->release_a, p->b,
                   p->release_b, forward, backward, p->result);
        }
        CHECK_EQ(forward, p->result);
        CHECK_EQ(backward, -p->result);
    }
}
