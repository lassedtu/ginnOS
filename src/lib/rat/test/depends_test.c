/**
 * @file depends_test.c
 * @brief the rat tests: packages that need other packages. the depends
 *        field, with good and bad texts; the order of the installs, with
 *        chains, a circle, a missing depend and one that is too old; the
 *        checks of an install; the reason of an install; the remove of
 *        a package that another package needs; and the packages that
 *        nothing needs.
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

/** update the test root from the test repository */
static void update_root(void)
{
    rat_t *rat = open_root();
    rat_update_t result;
    rat_error_t err;
    CHECK(rat && rat_update(rat, NULL, NULL, &result, &err) == 0);
    rat_close(rat);
}

/**
 * resolve one name on the test root.
 * @param order gets the names of the steps with a space between them,
 *        and a '*' after a step of a depend; or the error.
 * @return the result of rat_resolve.
 */
static int resolve(const char *name, char *order, size_t size)
{
    rat_t *rat = open_root();
    rat_index_t index;
    rat_error_t err;
    int result = -2;
    order[0] = '\0';
    if (rat && rat_index_load(rat, &index, &err) == 0)
    {
        rat_step_t *steps;
        int count;
        const char *names[] = {name};
        result = rat_resolve(rat, &index, names, 1, &steps, &count, &err);
        size_t used = 0;
        for (int i = 0; result == 0 && i < count; i++)
        {
            used += (size_t)snprintf(order + used, size - used, "%s%s%s%s", i ? " " : "",
                                     steps[i].remote->info.name, steps[i].as_depend ? "*" : "",
                                     steps[i].installed ? "^" : "");
        }
        if (result != 0)
        {
            snprintf(order, size, "%s", err.message);
        }
        rat_steps_free(steps);
        rat_index_free(&index);
    }
    rat_close(rat);
    return result;
}

/** resolve a name, and check the order of the steps, or a part of the error */
static void expect_order(const char *name, int result, const char *expected)
{
    char order[RAT_ERROR_MAX];
    int got = resolve(name, order, sizeof(order));
    bool good = got == result && (result == 0 ? same(order, expected) : contains(order, expected));
    if (!good)
    {
        printf("  resolve %s: %s\n", name, order);
    }
    CHECK(good);
}

/** install a package of the index on the test root */
static int install_one(const char *name, unsigned flags, rat_error_t *err)
{
    rat_t *rat = open_root();
    int result = rat ? rat_install_name(rat, name, flags, NULL, NULL, NULL, err) : -2;
    rat_close(rat);
    return result;
}

static void test_resolve(void)
{
    static const repo_package_t packages[] = {
        {"app", "1.0", "lib (>= 1.0)"},
        {"base", "1.0", NULL},
        {"lib", "1.0", "base"},
        {"top", "1.0", "left, right"},
        {"left", "1.0", "base"},
        {"right", "1.0", "base (>= 1.0-1)"},
        {"newer", "1.0", "lib (>= 2.0)"},
        {"lost", "1.0", "nothere"},
        {"ring-a", "1.0", "ring-b"},
        {"ring-b", "1.0", "ring-c"},
        {"ring-c", "1.0", "base, ring-a"},
    };
    new_repo_root();
    make_repo(1, packages, sizeof(packages) / sizeof(packages[0]));
    update_root();

    expect_order("base", 0, "base");
    expect_order("app", 0, "base* lib* app");
    expect_order("top", 0, "base* left* right* top");
    expect_order("newer", -1, "newer needs lib (>= 2.0), and the repository has 1.0-1");
    expect_order("lost", -1, "lost needs nothere, which the repository does not have");
    expect_order("ring-a", -1, "ring-a needs ring-b needs ring-c needs ring-a");
    expect_order("ring-b", -1, "ring-b needs ring-c needs ring-a needs ring-b");
    expect_order("gone", -1, "the repository has no package gone");

    // a name of the list that another name needs is not a depend
    rat_t *rat = open_root();
    rat_index_t index;
    rat_error_t err;
    CHECK(rat && rat_index_load(rat, &index, &err) == 0);
    const char *names[] = {"app", "lib"};
    rat_step_t *steps = NULL;
    int count = 0;
    CHECK(rat_resolve(rat, &index, names, 2, &steps, &count, &err) == 0);
    CHECK_EQ(count, 3);
    CHECK(count == 3 && steps[0].as_depend && !steps[1].as_depend && !steps[2].as_depend);
    rat_steps_free(steps);
    rat_index_free(&index);
    rat_close(rat);

    // without its depends an install is refused; RAT_NODEPS skips the check
    CHECK(install_one("lib", 0, &err) != 0 && contains(err.message, "needs base"));
    CHECK(install_one("lib", RAT_NODEPS, &err) == 0);

    // an installed depend that is good enough gets no step, and rat does
    // not walk its depends
    expect_order("app", 0, "app");
    CHECK(install_one("base", 0, &err) == 0);
    CHECK(install_one("app", 0, &err) == 0);

    // version 2.0 of lib: newer resolves; an installed lib 1.0 is upgraded
    static const repo_package_t second[] = {
        {"app", "1.0", "lib (>= 1.0)"},
        {"base", "1.0", NULL},
        {"lib", "2.0", "base"},
        {"newer", "1.0", "lib (>= 2.0)"},
    };
    make_repo(2, second, sizeof(second) / sizeof(second[0]));
    update_root();
    expect_order("newer", 0, "lib*^ newer");
    CHECK(install_one("newer", 0, &err) != 0 && contains(err.message, "lib (>= 2.0)"));
    CHECK(install_one("lib", 0, &err) == 0);
    CHECK(install_one("newer", 0, &err) == 0);

    // lib 1.0 again: newer cannot use it
    static const repo_package_t third[] = {
        {"lib", "1.0", "base"},
    };
    make_repo(3, third, 1);
    update_root();
    CHECK(install_one("lib", RAT_DOWNGRADE, &err) != 0 &&
          contains(err.message, "newer needs lib (>= 2.0), and this is 1.0-1"));
    CHECK(install_one("lib", RAT_DOWNGRADE | RAT_NODEPS, &err) == 0);
}

/** true if the package is installed with the mark */
static bool marked(const char *name, bool as_depend)
{
    rat_t *rat = open_root();
    rat_info_t info;
    rat_error_t err;
    bool result = rat && rat_info(rat, name, &info, &err) == 0 && info.as_depend == as_depend;
    if (result)
    {
        rat_info_free(&info);
    }
    rat_close(rat);
    return result;
}

static void test_reason(void)
{
    static const repo_package_t first[] = {
        {"app", "1.0", "lib"},
        {"lib", "1.0", NULL},
    };
    new_repo_root();
    make_repo(1, first, 2);
    update_root();
    rat_error_t err;
    CHECK(install_one("lib", RAT_DEPEND, &err) == 0);
    CHECK(install_one("app", 0, &err) == 0);
    CHECK(marked("lib", true));
    CHECK(marked("app", false));

    // an upgrade with RAT_DEPEND keeps the mark; without it, the person asked
    static const repo_package_t second[] = {
        {"app", "2.0", "lib"},
        {"lib", "2.0", NULL},
    };
    make_repo(2, second, 2);
    update_root();
    CHECK(install_one("lib", RAT_DEPEND, &err) == 0);
    CHECK(marked("lib", true));
    CHECK(install_one("app", RAT_DEPEND, &err) == 0);
    CHECK(marked("app", false));

    rat_t *rat = open_root();
    CHECK(rat && rat_set_reason(rat, "lib", false, &err) == 0);
    CHECK(rat && rat_set_reason(rat, "gone", false, &err) != 0);
    rat_close(rat);
    CHECK(marked("lib", false));

    // a package cannot bring its own reason
    char info[512];
    ratinfo_text(info, sizeof(info), "x", "1", 1);
    strcat(info, "reason = depend\n");
    gzFile gz = tb_open(at("reason.rat"));
    tb_member(gz, ".RATINFO", '0', 0644, info, strlen(info), NULL);
    tb_close(gz);
    rat_package_t package;
    CHECK(rat_package_read(at("reason.rat"), NULL, &package, &err) != 0 &&
          contains(err.message, "reason"));

    rat_info_t parsed;
    ratinfo_text(info, sizeof(info), "x", "1", 1);
    strcat(info, "reason = maybe\n");
    CHECK(rat_parse_info(info, &parsed, &err) != 0 && contains(err.message, "reason"));
}

static void test_remove_needed(void)
{
    static const repo_package_t packages[] = {
        {"app", "1.0", "lib"},
        {"tool", "1.0", "lib (>= 1.0)"},
        {"lib", "1.0", NULL},
    };
    new_repo_root();
    make_repo(1, packages, 3);
    update_root();
    rat_error_t err;
    CHECK(install_one("lib", RAT_DEPEND, &err) == 0);
    CHECK(install_one("app", 0, &err) == 0);
    CHECK(install_one("tool", 0, &err) == 0);

    rat_t *rat = open_root();
    CHECK(rat_remove(rat, "lib", 0, NULL, NULL, &err) != 0 &&
          contains(err.message, "app, tool need it"));
    CHECK(rat_remove(rat, "app", 0, NULL, NULL, &err) == 0);
    CHECK(rat_remove(rat, "lib", 0, NULL, NULL, &err) != 0 &&
          contains(err.message, "tool needs it"));
    CHECK(rat_remove(rat, "lib", RAT_NODEPS, NULL, NULL, &err) == 0);
    rat_close(rat);
    CHECK(!exists(at("root/bin/lib")));
}

/** the names of rat_unneeded with a space between them */
static void unneeded_text(char *out, size_t size)
{
    rat_t *rat = open_root();
    rat_info_t *infos;
    int count;
    rat_error_t err;
    out[0] = '\0';
    CHECK(rat && rat_unneeded(rat, &infos, &count, &err) == 0);
    size_t used = 0;
    for (int i = 0; rat && i < count; i++)
    {
        used += (size_t)snprintf(out + used, size - used, "%s%s", i ? " " : "", infos[i].name);
    }
    rat_infos_free(infos, count);
    rat_close(rat);
}

static void test_unneeded(void)
{
    static const repo_package_t packages[] = {
        {"app", "1.0", "lib"},
        {"lib", "1.0", "base"},
        {"base", "1.0", NULL},
        {"old", "1.0", "base"},
        {"loop-a", "1.0", "loop-b"},
        {"loop-b", "1.0", "loop-a"},
    };
    new_repo_root();
    make_repo(1, packages, 6);
    update_root();
    rat_error_t err;
    CHECK(install_one("base", RAT_DEPEND, &err) == 0);
    CHECK(install_one("lib", RAT_DEPEND, &err) == 0);
    CHECK(install_one("old", RAT_DEPEND, &err) == 0);
    CHECK(install_one("app", 0, &err) == 0);
    char text[256];
    unneeded_text(text, sizeof(text));
    CHECK(same(text, "old"));

    rat_t *rat = open_root();
    CHECK(rat_remove(rat, "app", 0, NULL, NULL, &err) == 0);
    rat_close(rat);
    unneeded_text(text, sizeof(text));
    CHECK(same(text, "base lib old"));

    // a package that the person asked for keeps its depends
    rat = open_root();
    CHECK(rat_set_reason(rat, "lib", false, &err) == 0);
    rat_close(rat);
    unneeded_text(text, sizeof(text));
    CHECK(same(text, "old"));

    // two depends that need each other, and nothing else needs them
    CHECK(install_one("loop-a", RAT_DEPEND | RAT_NODEPS, &err) == 0);
    CHECK(install_one("loop-b", RAT_DEPEND, &err) == 0);
    unneeded_text(text, sizeof(text));
    CHECK(same(text, "loop-a loop-b old"));
}

void test_depends(void)
{
    test_depends_field();
    test_resolve();
    test_reason();
    test_remove_needed();
    test_unneeded();
}
