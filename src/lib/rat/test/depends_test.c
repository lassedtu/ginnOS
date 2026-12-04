/**
 * @file depends_test.c
 * @brief the rat tests: packages that need other packages. the depends
 *        field, with good and bad texts.
 */

#include "hosttest.h"
#include "internal.h"
#include "testutil.h"

#include <stdio.h>
#include <string.h>

/** parse a .RATINFO of the package "x" with the depends field */
static int parse_depends_field(const char *depends, rat_info_t *info, rat_error_t *err)
{
    char text[1024];
    snprintf(text, sizeof(text),
             "[package]\nname = x\nversion = 1\nrelease = 1\narch = any\ninstalled_size = 1\n"
             "depends = %s\n",
             depends);
    return rat_parse_info(text, info, err);
}

/** a depends field that must be refused, with a part of the message */
static void refused(const char *depends, const char *part)
{
    rat_info_t info;
    rat_error_t err;
    int result = parse_depends_field(depends, &info, &err);
    if (result == 0 || !contains(err.message, part))
    {
        printf("  depends = %s: %s\n", depends, result == 0 ? "accepted" : err.message);
    }
    CHECK(result != 0 && contains(err.message, part));
}

static void test_depends_field(void)
{
    rat_info_t info;
    rat_error_t err;
    CHECK(parse_depends_field("zlib, lua (>= 5.4), ca-certificates (>=2026.01-2)", &info, &err) ==
          0);
    CHECK_EQ(info.depend_count, 3);
    if (info.depend_count == 3)
    {
        CHECK(same(info.depends[0].name, "zlib") && info.depends[0].version[0] == '\0');
        CHECK(same(info.depends[1].name, "lua") && same(info.depends[1].version, "5.4") &&
              info.depends[1].release == 0);
        CHECK(same(info.depends[2].name, "ca-certificates") &&
              same(info.depends[2].version, "2026.01") && info.depends[2].release == 2);

        char text[RAT_NAME_MAX + RAT_VERSION_MAX + 32];
        rat_depend_text(&info.depends[1], text, sizeof(text));
        CHECK(same(text, "lua (>= 5.4)"));
        rat_depend_text(&info.depends[2], text, sizeof(text));
        CHECK(same(text, "ca-certificates (>= 2026.01-2)"));

        // a version without a release accepts each release of it
        CHECK(rat_depend_satisfied(&info.depends[0], "0.1", 1));
        CHECK(rat_depend_satisfied(&info.depends[1], "5.4", 1));
        CHECK(rat_depend_satisfied(&info.depends[1], "5.10", 1));
        CHECK(!rat_depend_satisfied(&info.depends[1], "5.3.9", 7));
        CHECK(!rat_depend_satisfied(&info.depends[1], "5.4~rc1", 1));
        CHECK(!rat_depend_satisfied(&info.depends[2], "2026.01", 1));
        CHECK(rat_depend_satisfied(&info.depends[2], "2026.01", 2));
    }
    rat_info_free(&info);

    CHECK(parse_depends_field("", &info, &err) == 0);
    CHECK(info.depend_count == 0 && info.depends == NULL);
    rat_info_free(&info);

    refused("lua,", "not correct");
    refused(", lua", "not correct");
    refused("Lua", "not correct");
    refused("lua (> 5.4)", "not correct");
    refused("lua (<= 5.4)", "not correct");
    refused("lua (>= )", "not correct");
    refused("lua (>= 5.4", "not correct");
    refused("lua (>= 5.4) x", "not correct");
    refused("lua (>= 5.4-0)", "not correct");
    refused("lua (>= 5.4-x)", "not correct");
    refused("lua (>= 5/4)", "not correct");
    refused("lua lua", "not correct");
    refused("x", "needs itself");
    refused("lua, zlib, lua (>= 5)", "lua two times");

    char many[2048] = "";
    for (int i = 0; i <= RAT_DEPENDS_MAX; i++)
    {
        char one[16];
        snprintf(one, sizeof(one), "%sp%d", i ? "," : "", i);
        strcat(many, one);
    }
    refused(many, "more than");
}

void test_depends(void)
{
    test_depends_field();
}
