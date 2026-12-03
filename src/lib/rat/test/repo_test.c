/**
 * @file repo_test.c
 * @brief the rat tests: the repository, with a file:// repository in the
 *        work folder that the test key signs. update, install by name,
 *        the cache, and each failure: a changed index, a changed package,
 *        an older index, no index, a name that is not in the index.
 */

#include "hosttest.h"
#include "internal.h"
#include "signer.h"
#include "testutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/** a package of the test repository */
typedef struct
{
    const char *name;
    const char *version;
} repo_package_t;

/** the index section of a package file in the repository */
static void section_text(char *out, size_t size, const char *name, const char *version,
                         const char *file)
{
    char rel[256];
    snprintf(rel, sizeof(rel), "repo/%s", file);
    uint8_t sha[32];
    uint64_t file_size = 0;
    CHECK(rat_sha256_file(at(rel), sha, &file_size) == 0);
    char hex[65];
    rat_hex(sha, hex);
    snprintf(out, size,
             "[%s]\nname = %s\nversion = %s\nrelease = 1\narch = any\nfile = %s\n"
             "size = %llu\nsha256 = %s\ninstalled_size = 100000\n"
             "description = A test package\nlicence = MIT\n",
             name, name, version, file, (unsigned long long)file_size, hex);
}

/** write the index text and its signature into the repository */
static void sign_index(const char *text)
{
    write_text(at("repo/index.conf"), text);
    uint8_t signature[SIGNER_MAX];
    size_t n = signer_sign(source_path("keys/test-private.pem"), text, strlen(text), signature);
    CHECK(n > 0);
    FILE *f = fopen(at("repo/index.conf.sig"), "wb");
    if (f)
    {
        fwrite(signature, 1, n, f);
        fclose(f);
    }
}

/** a new repository with the packages, and an index with the sequence */
static void make_repo(unsigned sequence, const repo_package_t *packages, int count)
{
    rat_remove_tree(at("repo"));
    mkdir(at("repo"), 0755);
    char text[8192];
    int used = snprintf(text, sizeof(text), "generated = 2026-12-02\nsequence = %u\narch = " ARCH
                                            "\n",
                        sequence);
    for (int i = 0; i < count; i++)
    {
        char file[128];
        char rel[160];
        snprintf(file, sizeof(file), "%s-%s-1-any.rat", packages[i].name, packages[i].version);
        snprintf(rel, sizeof(rel), "repo/%s", file);
        make_demo(at(rel), packages[i].name, packages[i].version);
        char section[1024];
        section_text(section, sizeof(section), packages[i].name, packages[i].version, file);
        used += snprintf(text + used, sizeof(text) - (size_t)used, "\n%s", section);
    }
    sign_index(text);
}

/** a test root with the test key and a repos.conf for the repository */
static void new_repo_root(void)
{
    new_root();
    rat_mkdirs(at("root/" RAT_KEYS_DIR), 0755);
    add_key("test-public.pem");
    char text[1024];
    snprintf(text, sizeof(text), "[" ARCH "]\nurl = file://%s/\n", at("repo"));
    write_text(at("root/etc/rat/repos.conf"), text);
}

/** update the test root. @return the result of rat_update */
static int update(rat_update_t *result, rat_error_t *err)
{
    rat_t *rat = open_root();
    if (!rat)
    {
        return -2;
    }
    int r = rat_update(rat, NULL, NULL, result, err);
    rat_close(rat);
    return r;
}

/** install a package of the index on the test root */
static int install_name(const char *name, rat_error_t *err)
{
    rat_t *rat = open_root();
    if (!rat)
    {
        return -2;
    }
    int r = rat_install_name(rat, name, 0, NULL, NULL, NULL, err);
    rat_close(rat);
    return r;
}

/** the sequence of the index that the test root has, or 0 */
static uint64_t saved_sequence(void)
{
    rat_error_t err;
    rat_t *rat = rat_open(at("root"), false, &err);
    rat_index_t index;
    uint64_t sequence = 0;
    if (rat && rat_index_load(rat, &index, &err) == 0)
    {
        sequence = index.sequence;
        rat_index_free(&index);
    }
    rat_close(rat);
    return sequence;
}

static bool cache_empty(void)
{
    char rel[64];
    snprintf(rel, sizeof(rel), "root/" RAT_DB_DIR "/cache/demo-1.0-1-any.rat");
    char part[80];
    snprintf(part, sizeof(part), "%s.part", rel);
    return !exists(at(rel)) && !exists(at(part));
}

static void test_update_and_install(void)
{
    static const repo_package_t packages[] = {{"demo", "1.0"}, {"tool", "2.0"}};
    make_repo(3, packages, 2);
    new_repo_root();
    rat_error_t err;

    // no index yet
    CHECK(install_name("demo", &err) == -1 && contains(err.message, "run rat update"));

    rat_update_t result;
    CHECK(update(&result, &err) == 0);
    CHECK_EQ(result.count, 2);
    CHECK_EQ(result.sequence, 3);
    CHECK_EQ(result.old_sequence, 0);
    CHECK(same(result.generated, "2026-12-02"));
    CHECK_EQ(saved_sequence(), 3);

    CHECK(install_name("demo", &err) == 0);
    CHECK(exists(at("root/bin/demo")));
    CHECK(cache_empty());
    CHECK(install_name("demo", &err) == -1 && contains(err.message, "already installed"));

    CHECK(install_name("dmeo", &err) == -1 && contains(err.message, "no package dmeo") &&
          contains(err.message, "did you mean demo?"));
    CHECK(install_name("python", &err) == -1 && !contains(err.message, "did you mean"));
    CHECK(install_name("../x", &err) == -1 && contains(err.message, "not a package name"));

    // the same index again is accepted
    CHECK(update(&result, &err) == 0);
    CHECK_EQ(result.old_sequence, 3);
}

static void test_bad_repository(void)
{
    static const repo_package_t packages[] = {{"demo", "1.0"}};
    make_repo(5, packages, 1);
    new_repo_root();
    rat_error_t err;
    rat_update_t result;
    CHECK(update(&result, &err) == 0);

    // a changed index: refused, the old one stays
    size_t size;
    char *text = rat_read_file(at("repo/index.conf"), 65536, &size);
    if (text)
    {
        char *sequence = strstr(text, "sequence = 5");
        if (sequence)
        {
            sequence[11] = '9';
        }
        write_text(at("repo/index.conf"), text);
        free(text);
    }
    CHECK(update(&result, &err) == -1 && contains(err.message, "signature"));
    CHECK_EQ(saved_sequence(), 5);
    CHECK(!exists(at("root/" RAT_DB_DIR "/index.conf.download")));

    // an older index with a good signature: refused
    make_repo(4, packages, 1);
    CHECK(update(&result, &err) == -1 && contains(err.message, "older"));
    CHECK_EQ(saved_sequence(), 5);

    // a package file that is not the one of the index: deleted, nothing
    // installed. the index is at sequence 6 and the file changes after
    make_repo(6, packages, 1);
    CHECK(update(&result, &err) == 0);
    gzFile gz = start_package(at("repo/demo-1.0-1-any.rat"), "demo", "1.0");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_close(gz);
    CHECK(install_name("demo", &err) == -1 && contains(err.message, "damaged"));
    CHECK(!exists(at("root/bin/demo")));
    CHECK(cache_empty());

    // the saved signature is changed: the index is not used
    write_text(at("root/" RAT_DB_DIR "/index.conf.sig"), "bad");
    CHECK(install_name("demo", &err) == -1 && contains(err.message, "run rat update"));
    // and the sequence file still refuses an older index
    make_repo(4, packages, 1);
    CHECK(update(&result, &err) == -1 && contains(err.message, "older"));

    // no repository file, and a repository that is not there
    unlink(at("root/etc/rat/repos.conf"));
    CHECK(update(&result, &err) == -1 && contains(err.message, "repos.conf"));
    write_text(at("root/etc/rat/repos.conf"), "[" ARCH "]\nurl = http://example.com\n");
    CHECK(update(&result, &err) == -1 && contains(err.message, "https://"));
    char conf[1024];
    snprintf(conf, sizeof(conf), "[" ARCH "]\nurl = file://%s/nothing\n", at("repo"));
    write_text(at("root/etc/rat/repos.conf"), conf);
    CHECK(update(&result, &err) == -1 && contains(err.message, "cannot download"));
}

static void test_cache(void)
{
    static const repo_package_t packages[] = {{"demo", "1.0"}};
    make_repo(1, packages, 1);
    new_repo_root();
    rat_error_t err;
    rat_update_t result;
    CHECK(update(&result, &err) == 0);

    // a file in the cache that the index accepts is used without a download
    rat_mkdirs(at("root/" RAT_DB_DIR "/cache"), 0755);
    size_t size;
    char *data = rat_read_file(at("repo/demo-1.0-1-any.rat"), 1 << 20, &size);
    if (data)
    {
        CHECK(rat_write_file(at("root/" RAT_DB_DIR "/cache/demo-1.0-1-any.rat"), data, size,
                             0644) == 0);
        free(data);
    }
    unlink(at("repo/demo-1.0-1-any.rat"));
    CHECK(install_name("demo", &err) == 0);
    CHECK(cache_empty());

    write_text(at("root/" RAT_DB_DIR "/cache/old.rat"), "12345");
    rat_t *rat = open_root();
    uint64_t freed = 0;
    CHECK(rat && rat_clean(rat, &freed, &err) == 0);
    CHECK_EQ(freed, 5);
    CHECK(!exists(at("root/" RAT_DB_DIR "/cache")));
    rat_close(rat);

    // a handle for queries cannot change anything
    rat = rat_open(at("root"), false, &err);
    CHECK(rat && rat_update(rat, NULL, NULL, &result, &err) == -1);
    CHECK(rat && rat_install_name(rat, "demo", 0, NULL, NULL, NULL, &err) == -1);
    CHECK(rat && rat_clean(rat, &freed, &err) == -1);
    rat_close(rat);
}

/** the installed version of a package of the test root, or "" */
static void installed_version(const char *name, char out[RAT_VERSION_MAX + 1])
{
    rat_error_t err;
    rat_t *rat = rat_open(at("root"), false, &err);
    rat_info_t info;
    out[0] = '\0';
    if (rat && rat_info(rat, name, &info, &err) == 0)
    {
        snprintf(out, RAT_VERSION_MAX + 1, "%s", info.version);
        rat_info_free(&info);
    }
    rat_close(rat);
}

/** the packages that rat_upgradable gives, as "name old new;" */
static void upgradable_text(char *out, size_t size)
{
    rat_error_t err;
    rat_t *rat = rat_open(at("root"), false, &err);
    rat_index_t index;
    out[0] = '\0';
    if (!rat || rat_index_load(rat, &index, &err) != 0)
    {
        rat_close(rat);
        snprintf(out, size, "error");
        return;
    }
    rat_upgradable_t *items;
    int count;
    if (rat_upgradable(rat, &index, &items, &count, &err) == 0)
    {
        size_t used = 0;
        for (int i = 0; i < count && used < size; i++)
        {
            used += (size_t)snprintf(out + used, size - used, "%s %s %s;",
                                     items[i].installed.name, items[i].installed.version,
                                     items[i].remote->info.version);
        }
        rat_upgradables_free(items, count);
    }
    rat_index_free(&index);
    rat_close(rat);
}

static void test_upgrade_by_name(void)
{
    static const repo_package_t first[] = {{"alpha", "1.0"}, {"beta", "1.0"}};
    static const repo_package_t second[] = {{"alpha", "2.0"}, {"beta", "1.0"}, {"gamma", "1.0"}};
    static const repo_package_t third[] = {{"alpha", "1.5"}};
    make_repo(10, first, 2);
    new_repo_root();
    rat_error_t err;
    rat_update_t result;
    char text[256];
    char version[RAT_VERSION_MAX + 1];
    CHECK(update(&result, &err) == 0);
    CHECK(install_name("alpha", &err) == 0 && install_name("beta", &err) == 0);
    upgradable_text(text, sizeof(text));
    CHECK(same(text, ""));

    make_repo(11, second, 3);
    CHECK(update(&result, &err) == 0);
    upgradable_text(text, sizeof(text));
    CHECK(same(text, "alpha 1.0 2.0;"));
    CHECK(install_name("alpha", &err) == 0);
    installed_version("alpha", version);
    CHECK(same(version, "2.0") && !exists(at("root/" RAT_DB_DIR "/cache/alpha-2.0-1-any.rat")));
    CHECK(install_name("beta", &err) == -1 && contains(err.message, "already installed"));
    upgradable_text(text, sizeof(text));
    CHECK(same(text, ""));

    // an older version in the index, and a package that is gone from it
    make_repo(12, third, 1);
    CHECK(update(&result, &err) == 0);
    CHECK(install_name("alpha", &err) == -1 &&
          contains(err.message, "newer than 1.5-1 in the repository"));
    upgradable_text(text, sizeof(text));
    CHECK(same(text, ""));
    installed_version("beta", version);
    CHECK(same(version, "1.0"));
}

void test_repository(void)
{
    test_update_and_install();
    test_upgrade_by_name();
    test_bad_repository();
    test_cache();
}
