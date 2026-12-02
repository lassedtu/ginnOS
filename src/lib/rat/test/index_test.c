/**
 * @file index_test.c
 * @brief the rat tests: the parser of index.conf. a good index, one bad
 *        index for each field, the search, and the names for "did you
 *        mean".
 */

#include "hosttest.h"
#include "internal.h"
#include "testutil.h"

#include <stdio.h>
#include <string.h>

#define SHA_A "3c9e000000000000000000000000000000000000000000000000000000000001"

/** one package section; the fields are given as text */
static void package_text(char *out, size_t size, const char *section, const char *name,
                         const char *arch, const char *file, const char *file_size,
                         const char *sha)
{
    snprintf(out, size,
             "[%s]\nname = %s\nversion = 1.0\nrelease = 2\narch = %s\nfile = %s\n"
             "size = %s\nsha256 = %s\ninstalled_size = 300\n"
             "description = The %s package\nlicence = MIT\n",
             section, name, arch, file, file_size, sha, name);
}

/** an index with a head and one package */
static void index_text(char *out, size_t size, const char *head, const char *package)
{
    snprintf(out, size, "%s\n%s", head, package);
}

static const char *const HEAD = "generated = 2026-12-02\nsequence = 7\narch = " ARCH "\n";

/** parse an index that must be refused with part in the message */
static void refused(const char *what, const char *text, const char *part)
{
    rat_index_t index;
    rat_error_t err;
    int result = rat_index_parse(text, ARCH, &index, &err);
    if (result == 0 || !contains(err.message, part))
    {
        printf("  %s: %s\n", what, result == 0 ? "accepted" : err.message);
    }
    CHECK(result == -1 && contains(err.message, part));
}

/** a bad package section, in an index with a good head */
static void refused_package(const char *what, const char *section, const char *name,
                            const char *arch, const char *file, const char *file_size,
                            const char *sha, const char *part)
{
    char package[1024];
    char text[2048];
    package_text(package, sizeof(package), section, name, arch, file, file_size, sha);
    index_text(text, sizeof(text), HEAD, package);
    refused(what, text, part);
}

static void test_good_index(void)
{
    char zeta[1024];
    char lua[1024];
    char text[4096];
    package_text(zeta, sizeof(zeta), "zeta", "zeta", "any", "zeta-1.0-2-any.rat", "10", SHA_A);
    package_text(lua, sizeof(lua), "lua", "lua", ARCH, "lua-1.0-2-" ARCH ".rat", "119010",
                 SHA_A);
    snprintf(text, sizeof(text), "%s\n%s\n%s", HEAD, zeta, lua);

    rat_index_t index;
    rat_error_t err;
    CHECK(rat_index_parse(text, ARCH, &index, &err) == 0);
    CHECK_EQ(index.count, 2);
    CHECK_EQ(index.sequence, 7);
    CHECK(same(index.generated, "2026-12-02"));
    CHECK_EQ(index.generated_days, 20789); // 2026-12-02 is day 20789 from 1970-01-01
    if (index.count == 2)
    {
        CHECK(same(index.packages[0].info.name, "lua"));
        CHECK(same(index.packages[1].info.name, "zeta"));
        CHECK_EQ(index.packages[0].size, 119010);
        CHECK_EQ(index.packages[0].sha256[0], 0x3c);
        CHECK_EQ(index.packages[0].sha256[31], 0x01);
        CHECK(same(index.packages[0].file, "lua-1.0-2-" ARCH ".rat"));
        CHECK(index.packages[0].info.installed == NULL);
    }

    CHECK(rat_index_find(&index, "lua") == &index.packages[0]);
    CHECK(rat_index_find(&index, "zeta") == &index.packages[1]);
    CHECK(rat_index_find(&index, "lu") == NULL);
    CHECK(rat_index_find(&index, "zz") == NULL);

    CHECK(rat_remote_matches(&index.packages[0], "LU"));
    CHECK(rat_remote_matches(&index.packages[1], "package"));
    CHECK(!rat_remote_matches(&index.packages[0], "python"));

    const char *names[4];
    CHECK_EQ(rat_index_similar(&index, "lau", names, 4), 1);
    CHECK(same(names[0], "lua"));
    CHECK_EQ(rat_index_similar(&index, "zet", names, 4), 1);
    CHECK_EQ(rat_index_similar(&index, "python", names, 4), 0);
    rat_index_free(&index);

    // an index with no packages is correct
    CHECK(rat_index_parse(HEAD, ARCH, &index, &err) == 0);
    CHECK_EQ(index.count, 0);
    rat_index_free(&index);
}

static void test_bad_head(void)
{
    refused("no generated", "sequence = 1\narch = " ARCH "\n", "generated");
    refused("bad date", "generated = 2026-13-01\nsequence = 1\narch = " ARCH "\n", "generated");
    refused("date text", "generated = today\nsequence = 1\narch = " ARCH "\n", "generated");
    refused("no sequence", "generated = 2026-12-02\narch = " ARCH "\n", "sequence");
    refused("sequence 0", "generated = 2026-12-02\nsequence = 0\narch = " ARCH "\n", "sequence");
    refused("sequence text", "generated = 2026-12-02\nsequence = -1\narch = " ARCH "\n",
            "sequence");
    refused("no arch", "generated = 2026-12-02\nsequence = 1\n", "no architecture");
    refused("other arch", "generated = 2026-12-02\nsequence = 1\narch = arm\n", "for arm");
}

static void test_bad_packages(void)
{
    const char *file = "lua-1.0-2-" ARCH ".rat";
    refused_package("other name", "lua", "luajit", ARCH, file, "10", SHA_A,
                    "not the name of the section");
    refused_package("bad section", "Lua", "Lua", ARCH, file, "10", SHA_A, "not a package name");
    refused_package("other arch", "lua", "lua", "arm", file, "10", SHA_A, "\"arch\"");
    refused_package("path in file", "lua", "lua", ARCH, "../../etc/passwd", "10", SHA_A,
                    "\"file\" must be");
    refused_package("folder in file", "lua", "lua", ARCH, "x/lua-1.0-2-" ARCH ".rat", "10",
                    SHA_A, "\"file\" must be");
    refused_package("size 0", "lua", "lua", ARCH, file, "0", SHA_A, "\"size\"");
    refused_package("size text", "lua", "lua", ARCH, file, "10k", SHA_A, "\"size\"");
    refused_package("short sha", "lua", "lua", ARCH, file, "10", "3c9e", "\"sha256\"");
    refused_package("sha text", "lua", "lua", ARCH, file, "10",
                    "zz9e000000000000000000000000000000000000000000000000000000000001",
                    "\"sha256\"");

    // the other architecture, in a correct section of its own
    const char *other = strcmp(ARCH, "i686") == 0 ? "x86_64" : "i686";
    char package[1024];
    char text[2048];
    char other_file[64];
    snprintf(other_file, sizeof(other_file), "lua-1.0-2-%s.rat", other);
    package_text(package, sizeof(package), "lua", "lua", other, other_file, "10", SHA_A);
    index_text(text, sizeof(text), HEAD, package);
    refused("package of other arch", text, "not " ARCH);
}

void test_index(void)
{
    test_good_index();
    test_bad_head();
    test_bad_packages();
}
