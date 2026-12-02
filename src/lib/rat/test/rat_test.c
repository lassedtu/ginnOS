/**
 * @file rat_test.c
 * @brief host tests of librat (make host-test): the package reader with a
 *        good package and one bad package for each rule; install, remove,
 *        the queries and verify on a root folder in build/host-test; and
 *        transactions that stop after each operation.
 */

#include "crypt.h"
#include "hosttest.h"
#include "internal.h"
#include "rat.h"
#include "tarball.h"

#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __x86_64__
#define ARCH "x86_64"
#else
#define ARCH "i686"
#endif

static const char *const LUA_TEXT = "print('hello')\n";
static const char *const DOC_TEXT = "the licence\n";

static bool same(const char *a, const char *b)
{
    return a && b && strcmp(a, b) == 0;
}

static bool contains(const char *text, const char *part)
{
    return strstr(text, part) != NULL;
}

/** a .RATINFO with the name and version, for any architecture */
static void ratinfo_text(char *out, size_t size, const char *name, const char *version,
                         unsigned long installed_size)
{
    snprintf(out, size,
             "[package]\nname = %s\nversion = %s\nrelease = 1\narch = any\n"
             "description = A test package\nlicence = MIT\ninstalled_size = %lu\n",
             name, version, installed_size);
}

/** start a package: open it and write .RATINFO */
static gzFile start_package(const char *path, const char *name, const char *version)
{
    char info[512];
    ratinfo_text(info, sizeof(info), name, version, 100000);
    gzFile gz = tb_open(path);
    tb_member(gz, ".RATINFO", '0', 0644, info, strlen(info), NULL);
    return gz;
}

/**
 * the package "demo": bin/demo, a link bin/demo-link to it, and the
 * folder share/demo with a document.
 */
static void make_demo(const char *path, const char *name, const char *version)
{
    gzFile gz = start_package(path, name, version);
    char file[64];
    char link[64];
    char share[64];
    char doc[96];
    snprintf(file, sizeof(file), "bin/%s", name);
    snprintf(link, sizeof(link), "bin/%s-link", name);
    snprintf(share, sizeof(share), "share/%s", name);
    snprintf(doc, sizeof(doc), "share/%s/doc", name);
    tb_member(gz, "bin/", '5', 0755, NULL, 0, NULL);
    tb_member(gz, file, '0', 0755, LUA_TEXT, strlen(LUA_TEXT), NULL);
    tb_member(gz, link, '2', 0777, NULL, 0, name);
    tb_member(gz, "share", '5', 0755, NULL, 0, NULL);
    tb_member(gz, share, '5', 0755, NULL, 0, NULL);
    tb_member(gz, doc, '0', 0644, DOC_TEXT, strlen(DOC_TEXT), NULL);
    tb_close(gz);
}

static char work[512];

/** a path in the work folder */
static const char *at(const char *rel)
{
    static char paths[8][768];
    static int next;
    char *path = paths[next++ % 8];
    snprintf(path, sizeof(paths[0]), "%s/%s", work, rel);
    return path;
}

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f)
    {
        fputs(text, f);
        fclose(f);
    }
}

static bool exists(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0;
}

/**
 * a new root folder: bin (with bin/sh), etc/passwd and an empty rat
 * database. base.files lists them.
 */
static void new_root(void)
{
    rat_remove_tree(at("root"));
    rat_mkdirs(at("root/" RAT_DB_DIR "/installed"), 0755);
    mkdir(at("root/bin"), 0755);
    mkdir(at("root/etc"), 0755);
    write_text(at("root/bin/sh"), "base shell\n");
    write_text(at("root/etc/passwd"), "root\n");
    write_text(at("root/" RAT_DB_DIR "/base.files"), "# base\nbin\nbin/sh\netc\netc/passwd\n");
}

static void ignore_note(void *context, const char *text)
{
    (void)context;
    (void)text;
}

/** keeps the last note, and counts them */
typedef struct
{
    char last[RAT_ERROR_MAX];
    int count;
} notes_t;

static void keep_note(void *context, const char *text)
{
    notes_t *notes = context;
    snprintf(notes->last, sizeof(notes->last), "%s", text);
    notes->count++;
}

static void test_good_package(void)
{
    make_demo(at("demo.rat"), "demo", "1.0");
    rat_package_t package;
    rat_error_t err;
    CHECK(rat_package_read(at("demo.rat"), ARCH, &package, &err) == 0);
    CHECK(same(package.info.name, "demo"));
    CHECK(same(package.info.version, "1.0"));
    CHECK_EQ(package.info.release, 1);
    CHECK(same(package.info.description, "A test package"));
    CHECK_EQ(package.count, 6);
    if (package.count == 6)
    {
        // sorted by path
        CHECK(same(package.entries[0].path, "bin"));
        CHECK(same(package.entries[1].path, "bin/demo"));
        CHECK(same(package.entries[2].path, "bin/demo-link"));
        CHECK(same(package.entries[2].target, "demo"));
        CHECK_EQ(package.entries[1].mode, 0755);
        CHECK_EQ(package.entries[1].size, strlen(LUA_TEXT));
        uint8_t sha[32];
        sha256(LUA_TEXT, strlen(LUA_TEXT), sha);
        CHECK(memcmp(sha, package.entries[1].sha256, 32) == 0);
    }
    rat_package_free(&package);
}

/** the result of reading a package that must be refused */
static void expect_refused(const char *what, const char *part)
{
    rat_package_t package;
    rat_error_t err = {{0}};
    int result = rat_package_read(at("bad.rat"), ARCH, &package, &err);
    CHECK(result == -1);
    if (result == 0)
    {
        printf("  %s: the bad package was read\n", what);
        rat_package_free(&package);
    }
    else if (!contains(err.message, part))
    {
        printf("  %s: the message \"%s\" has no \"%s\"\n", what, err.message, part);
        CHECK(false);
    }
}

/** a package with one member after bin/ */
static void bad_member(const char *what, const char *name, char type, unsigned mode,
                       const char *data, const char *link, const char *part)
{
    gzFile gz = start_package(at("bad.rat"), "bad", "1");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, name, type, mode, data, data ? strlen(data) : 0, link);
    tb_close(gz);
    expect_refused(what, part);
}

static void test_bad_paths(void)
{
    bad_member("absolute", "/bin/x", '0', 0644, "x", NULL, "absolute");
    bad_member("dot dot", "bin/../x", '0', 0644, "x", NULL, "\"..\"");
    bad_member("dot", "bin/./x", '0', 0644, "x", NULL, "\".\"");
    bad_member("empty part", "bin//x", '0', 0644, "x", NULL, "empty part");
    bad_member("control character", "bin/a\nb", '0', 0644, "x", NULL, "control character");
    bad_member("hard link", "bin/h", '1', 0644, NULL, "bin", "type '1'");
    bad_member("device", "bin/d", '3', 0644, NULL, NULL, "type '3'");
    bad_member("named pipe", "bin/p", '6', 0644, NULL, NULL, "type '6'");
    bad_member("setuid", "bin/s", '0', 04755, "x", NULL, "setuid");
    bad_member("sticky folder", "bin/t", '5', 01777, NULL, NULL, "sticky");
    bad_member("absolute link", "bin/l", '2', 0777, NULL, "/etc/passwd", "absolute");
    bad_member("link out", "bin/l", '2', 0777, NULL, "../../etc/passwd", "outside");
    bad_member("database", "var/lib/rat/installed/x", '0', 0644, "x", NULL, "not allowed");
    bad_member("dev", "dev/x", '0', 0644, "x", NULL, "not allowed");
    bad_member("second ratinfo", ".RATINFO", '0', 0644, "x", NULL, "not allowed");
    bad_member("no folder", "lib/x", '0', 0644, "x", NULL, "not in the package");

    // a prefix of 155 bytes, '/' and a name of 100 bytes: 256 bytes in all
    char long_name[257];
    memset(long_name, 'a', 256);
    memcpy(long_name, "bin/", 4);
    long_name[155] = '/';
    long_name[256] = '\0';
    bad_member("too long", long_name, '0', 0644, "x", NULL, "longer than 255");

    // a path through a link of the package
    gzFile gz = start_package(at("bad.rat"), "bad", "1");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/l", '2', 0777, NULL, 0, ".");
    tb_member(gz, "bin/l/x", '0', 0644, "x", 1, NULL);
    tb_close(gz);
    expect_refused("through a link", "not a folder in the package");

    // a path two times
    gz = start_package(at("bad.rat"), "bad", "1");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/x", '0', 0644, "x", 1, NULL);
    tb_member(gz, "./bin/x", '0', 0644, "y", 1, NULL);
    tb_close(gz);
    expect_refused("two times", "two times");
}

/** a package whose .RATINFO is the text */
static void bad_ratinfo(const char *what, const char *info, const char *part)
{
    gzFile gz = tb_open(at("bad.rat"));
    tb_member(gz, ".RATINFO", '0', 0644, info, strlen(info), NULL);
    tb_close(gz);
    expect_refused(what, part);
}

static void test_bad_ratinfo(void)
{
    bad_ratinfo("no version", "[package]\nname = x\nrelease = 1\narch = any\ninstalled_size = 1\n",
                "\"version\" is missing");
    bad_ratinfo("bad name",
                "[package]\nname = X!\nversion = 1\nrelease = 1\narch = any\ninstalled_size = 1\n",
                "\"name\"");
    bad_ratinfo("release 0",
                "[package]\nname = x\nversion = 1\nrelease = 0\narch = any\ninstalled_size = 1\n",
                "release");
    bad_ratinfo("other arch",
                "[package]\nname = x\nversion = 1\nrelease = 1\narch = " ARCH "x\n"
                "installed_size = 1\n",
                "\"arch\"");
    bad_ratinfo("installed field",
                "[package]\nname = x\nversion = 1\nrelease = 1\narch = any\ninstalled_size = 1\n"
                "installed = yesterday\n",
                "installed");

    char info[512];
    snprintf(info, sizeof(info),
             "[package]\nname = x\nversion = 1\nrelease = 1\narch = %s\ninstalled_size = 1\n",
             strcmp(ARCH, "i686") == 0 ? "x86_64" : "i686");
    bad_ratinfo("wrong machine", info, "the package is for");

    // .RATINFO is not the first member
    gzFile gz = tb_open(at("bad.rat"));
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_close(gz);
    expect_refused("not first", "first member is not .RATINFO");

    // the files are larger than installed_size
    ratinfo_text(info, sizeof(info), "x", "1", 3);
    gz = tb_open(at("bad.rat"));
    tb_member(gz, ".RATINFO", '0', 0644, info, strlen(info), NULL);
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/x", '0', 0644, "four", 4, NULL);
    tb_close(gz);
    expect_refused("too large", "installed_size");
}

static void test_bad_archives(void)
{
    // not gzip
    write_text(at("bad.rat"), "this is text, not a package\n");
    expect_refused("not gzip", "not gzip");

    // gzip with nothing in it
    gzFile gz = tb_open(at("bad.rat"));
    gzclose(gz);
    expect_refused("empty", "empty");

    // a bad checksum
    gz = start_package(at("bad.rat"), "bad", "1");
    uint8_t block[TB_BLOCK];
    tb_header(block, "bin", '5', 0755, 0, NULL);
    block[0] = 'B';
    tb_raw(gz, block, NULL, 0);
    tb_close(gz);
    expect_refused("checksum", "checksum");

    // GNU tar magic
    gz = start_package(at("bad.rat"), "bad", "1");
    tb_header(block, "bin", '5', 0755, 0, NULL);
    memcpy(block + 257, "ustar  ", 8);
    tb_checksum(block);
    tb_raw(gz, block, NULL, 0);
    tb_close(gz);
    expect_refused("gnu magic", "not POSIX ustar");

    // a pax header
    gz = start_package(at("bad.rat"), "bad", "1");
    tb_member(gz, "pax", 'x', 0644, "20 path=bin/longer\n", 19, NULL);
    tb_close(gz);
    expect_refused("pax", "type 'x'");

    // a folder with data
    gz = start_package(at("bad.rat"), "bad", "1");
    tb_header(block, "bin", '5', 0755, 1, NULL);
    tb_raw(gz, block, "x", 1);
    tb_close(gz);
    expect_refused("folder data", "folder or link with data");

    // the archive stops in the middle of the data
    gz = start_package(at("bad.rat"), "bad", "1");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_header(block, "bin/x", '0', 0644, 4000, NULL);
    gzwrite(gz, block, TB_BLOCK);
    gzwrite(gz, "short", 5);
    gzclose(gz);
    expect_refused("cut data", "ends");

    // the gzip stream stops: the message gives the file name one time only
    make_demo(at("demo.rat"), "demo", "1.0");
    static uint8_t bytes[4096];
    FILE *f = fopen(at("demo.rat"), "rb");
    size_t size = f ? fread(bytes, 1, sizeof(bytes), f) : 0;
    if (f)
    {
        fclose(f);
    }
    f = fopen(at("bad.rat"), "wb");
    if (f)
    {
        fwrite(bytes, 1, size / 2, f);
        fclose(f);
    }
    rat_package_t cut;
    rat_error_t cut_err;
    CHECK(rat_package_read(at("bad.rat"), ARCH, &cut, &cut_err) == -1);
    const char *second = strstr(cut_err.message, at("bad.rat"));
    CHECK(second && !strstr(second + strlen(at("bad.rat")), "bad.rat"));

    // no end blocks
    gz = start_package(at("bad.rat"), "bad", "1");
    gzclose(gz);
    expect_refused("no end", "no end blocks");

    // data after the end
    gz = start_package(at("bad.rat"), "bad", "1");
    static const uint8_t zeros[2 * TB_BLOCK];
    gzwrite(gz, zeros, sizeof(zeros));
    tb_header(block, "bin", '5', 0755, 0, NULL);
    gzwrite(gz, block, TB_BLOCK);
    gzclose(gz);
    expect_refused("after end", "after the end");

    // a file that is not there
    rat_package_t package;
    rat_error_t err;
    CHECK(rat_package_read(at("missing.rat"), ARCH, &package, &err) == -1);
}

/** open the test root for writing */
static rat_t *open_root(void)
{
    rat_error_t err;
    rat_t *rat = rat_open(at("root"), true, &err);
    CHECK(rat != NULL);
    if (!rat)
    {
        printf("  rat_open: %s\n", err.message);
    }
    return rat;
}

static int install(rat_t *rat, const char *file, unsigned flags, notes_t *notes, rat_error_t *err)
{
    return rat_install_file(rat, file, flags, notes ? keep_note : ignore_note, notes, err);
}

static void test_install_and_queries(void)
{
    new_root();
    make_demo(at("demo.rat"), "demo", "1.0");
    rat_t *rat = open_root();
    if (!rat)
    {
        return;
    }
    rat_error_t err;
    CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == 0);

    struct stat st;
    CHECK(lstat(at("root/bin/demo"), &st) == 0 && S_ISREG(st.st_mode) &&
          (st.st_mode & 0777) == 0755);
    char target[64] = {0};
    CHECK(readlink(at("root/bin/demo-link"), target, sizeof(target) - 1) == 4 &&
          same(target, "demo"));
    CHECK(exists(at("root/share/demo/doc")));
    CHECK(!exists(at("root/" RAT_DB_DIR "/stage")));
    CHECK(!exists(at("root/" RAT_DB_DIR "/transaction")));

    rat_info_t *infos;
    int count;
    CHECK(rat_list(rat, &infos, &count, &err) == 0 && count == 1);
    if (count == 1)
    {
        CHECK(same(infos[0].name, "demo") && same(infos[0].version, "1.0"));
        CHECK(infos[0].installed && contains(infos[0].installed, "UTC"));
    }
    rat_infos_free(infos, count);

    rat_entry_t *entries;
    CHECK(rat_files(rat, "demo", &entries, &count, &err) == 0 && count == 6);
    rat_entries_free(entries, count);

    char owner[RAT_NAME_MAX + 1];
    CHECK(rat_owner(rat, "/bin/demo", owner, &err) == 0 && same(owner, "demo"));
    CHECK(rat_owner(rat, "/bin/sh", owner, &err) == 0 && same(owner, ""));
    CHECK(rat_owner(rat, "/bin", owner, &err) == 0 && same(owner, "demo"));
    CHECK(rat_owner(rat, "/nothing", owner, &err) == -1 && contains(err.message, "no package"));
    CHECK(rat_owner(rat, "bin/demo", owner, &err) == -1);
    CHECK(rat_owner(rat, "/bin/../etc", owner, &err) == -1);

    int problems;
    CHECK(rat_verify(rat, "demo", NULL, NULL, &problems, &err) == 0 && problems == 0);
    rat_info_t info;
    CHECK(rat_info(rat, "other", &info, &err) == -1 && contains(err.message, "not installed"));

    // the same package again, and another version
    CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == -1 &&
          contains(err.message, "already installed"));
    make_demo(at("demo2.rat"), "demo", "2.0");
    CHECK(install(rat, at("demo2.rat"), 0, NULL, &err) == -1 &&
          contains(err.message, "remove it first"));
    CHECK(!exists(at("root/" RAT_DB_DIR "/stage")));
    rat_close(rat);
}

static void test_verify(void)
{
    new_root();
    make_demo(at("demo.rat"), "demo", "1.0");
    rat_t *rat = open_root();
    if (!rat)
    {
        return;
    }
    rat_error_t err;
    CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == 0);
    write_text(at("root/bin/demo"), "changed\n");
    chmod(at("root/bin/demo"), 0755);
    chmod(at("root/share/demo/doc"), 0600);
    unlink(at("root/bin/demo-link"));
    notes_t notes = {{0}, 0};
    int problems;
    CHECK(rat_verify(rat, "demo", keep_note, &notes, &problems, &err) == 0);
    CHECK_EQ(problems, 3);
    CHECK_EQ(notes.count, 3);
    rat_close(rat);
}

static void test_conflicts(void)
{
    new_root();
    rat_t *rat = open_root();
    if (!rat)
    {
        return;
    }
    rat_error_t err;

    // a file of the base system
    gzFile gz = start_package(at("c.rat"), "c", "1");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/sh", '0', 0755, "x", 1, NULL);
    tb_close(gz);
    CHECK(install(rat, at("c.rat"), RAT_FORCE, NULL, &err) == -1 &&
          contains(err.message, "base system"));

    // a file of another package
    make_demo(at("demo.rat"), "demo", "1.0");
    CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == 0);
    gz = start_package(at("c.rat"), "c", "1");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/demo", '0', 0755, "x", 1, NULL);
    tb_close(gz);
    CHECK(install(rat, at("c.rat"), RAT_FORCE, NULL, &err) == -1 &&
          contains(err.message, "the package demo"));

    // a file that no package owns: refused, then replaced with RAT_FORCE
    write_text(at("root/bin/stray"), "mine\n");
    gz = start_package(at("c.rat"), "c", "1");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/stray", '0', 0755, "x", 1, NULL);
    tb_close(gz);
    CHECK(install(rat, at("c.rat"), 0, NULL, &err) == -1 && contains(err.message, "--force"));
    notes_t notes = {{0}, 0};
    CHECK(install(rat, at("c.rat"), RAT_FORCE, &notes, &err) == 0);
    CHECK(notes.count == 1 && contains(notes.last, "/bin/stray"));

    // a file where the package has a folder
    write_text(at("root/thing"), "x\n");
    gz = start_package(at("d.rat"), "d", "1");
    tb_member(gz, "thing", '5', 0755, NULL, 0, NULL);
    tb_close(gz);
    CHECK(install(rat, at("d.rat"), RAT_FORCE, NULL, &err) == -1 &&
          contains(err.message, "in the way"));

    // nothing was left by the refused installs
    rat_info_t info;
    CHECK(rat_info(rat, "d", &info, &err) == -1);
    CHECK(!exists(at("root/" RAT_DB_DIR "/stage")));
    rat_close(rat);
}

static void test_remove(void)
{
    new_root();
    make_demo(at("demo.rat"), "demo", "1.0");
    make_demo(at("other.rat"), "other", "1.0");
    rat_t *rat = open_root();
    if (!rat)
    {
        return;
    }
    rat_error_t err;
    CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == 0);
    CHECK(install(rat, at("other.rat"), 0, NULL, &err) == 0);
    write_text(at("root/share/demo/doc"), "changed by the user\n");
    write_text(at("root/share/demo/mine"), "a file of the user\n");

    notes_t notes = {{0}, 0};
    CHECK(rat_remove(rat, "demo", keep_note, &notes, &err) == 0);
    CHECK(notes.count == 1 && contains(notes.last, "changed"));
    CHECK(!exists(at("root/bin/demo")));
    CHECK(!exists(at("root/bin/demo-link")));
    CHECK(!exists(at("root/share/demo/doc")));
    CHECK(exists(at("root/share/demo/mine"))); // the folder stays: it is not empty
    CHECK(exists(at("root/bin/sh")));          // bin is in the base
    CHECK(exists(at("root/share")));           // the other package uses it
    CHECK(exists(at("root/bin/other")));
    rat_info_t info;
    CHECK(rat_info(rat, "demo", &info, &err) == -1);

    CHECK(rat_remove(rat, "other", NULL, NULL, &err) == 0);
    CHECK(!exists(at("root/share/other")));
    CHECK(exists(at("root/share"))); // share/demo/mine is still in it
    CHECK(rat_remove(rat, "other", NULL, NULL, &err) == -1 &&
          contains(err.message, "not installed"));
    rat_close(rat);
}

/** the package is installed completely, and nothing of the change is left */
static bool installed_well(rat_t *rat, const char *name)
{
    rat_error_t err;
    int problems = -1;
    return rat_verify(rat, name, NULL, NULL, &problems, &err) == 0 && problems == 0 &&
           !exists(at("root/" RAT_DB_DIR "/stage")) &&
           !exists(at("root/" RAT_DB_DIR "/transaction"));
}

static void test_interrupted(void)
{
    make_demo(at("demo.rat"), "demo", "1.0");
    // the install has 7 operations: a note, 2 folders (share and share/demo),
    // 3 moves and the record. stop before each of them
    for (int stop = 0; stop < 7; stop++)
    {
        new_root();
        rat_t *rat = open_root();
        if (!rat)
        {
            return;
        }
        rat_error_t err;
        rat_test_stop_after = stop;
        CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == -1);
        CHECK(contains(err.message, "run rat again"));
        rat_test_stop_after = -1;
        rat_close(rat);

        rat_t *query = rat_open(at("root"), false, &err);
        CHECK(query && rat_pending(query));
        rat_close(query);

        rat = open_root();
        if (!rat)
        {
            return;
        }
        CHECK(rat_recovered(rat) && contains(rat_recovered(rat), "install demo 1.0-1"));
        CHECK(installed_well(rat, "demo"));
        rat_close(rat);
    }

    // a remove that stops is finished too. it has 7 operations: a note, 3
    // removes, 2 folders (bin is in the base) and the unrecord
    for (int stop = 0; stop < 7; stop++)
    {
        new_root();
        rat_t *rat = open_root();
        rat_error_t err;
        CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == 0);
        rat_test_stop_after = stop;
        CHECK(rat_remove(rat, "demo", NULL, NULL, &err) == -1);
        rat_test_stop_after = -1;
        rat_close(rat);
        rat = open_root();
        rat_info_t info;
        CHECK(rat && rat_recovered(rat) && rat_info(rat, "demo", &info, &err) == -1);
        CHECK(!exists(at("root/bin/demo")) && !exists(at("root/share/demo")));
        rat_close(rat);
    }

    // a stage folder without a list: the change had not started
    new_root();
    mkdir(at("root/" RAT_DB_DIR "/stage"), 0700);
    write_text(at("root/" RAT_DB_DIR "/stage/f00"), "half\n");
    rat_t *rat = open_root();
    CHECK(rat && rat_recovered(rat) && contains(rat_recovered(rat), "before it started"));
    CHECK(!exists(at("root/" RAT_DB_DIR "/stage")));
    rat_close(rat);

    // a damaged list is not done
    new_root();
    write_text(at("root/" RAT_DB_DIR "/transaction"), "rat-transaction 1\nremove bin/sh\n");
    rat_error_t err;
    CHECK(rat_open(at("root"), true, &err) == NULL && contains(err.message, "damaged"));
    CHECK(exists(at("root/bin/sh")));
}

static void test_lock_and_open(void)
{
    new_root();
    rat_error_t err;
    rat_t *first = open_root();
    rat_t *second = rat_open(at("root"), true, &err);
    CHECK(second == NULL && contains(err.message, "another rat"));
    rat_t *query = rat_open(at("root"), false, &err);
    CHECK(query != NULL);
    CHECK(query && rat_install_file(query, at("demo.rat"), 0, NULL, NULL, &err) == -1);
    rat_close(query);
    rat_close(first);
    second = open_root();
    rat_close(second);

    CHECK(rat_open(at("nowhere"), false, &err) == NULL && contains(err.message, "missing"));
}

static void test_damaged_record(void)
{
    new_root();
    make_demo(at("demo.rat"), "demo", "1.0");
    rat_t *rat = open_root();
    if (!rat)
    {
        return;
    }
    rat_error_t err;
    CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == 0);
    write_text(at("root/" RAT_DB_DIR "/installed/demo/files"), "f\t0755\tnot-a-hash\tbin/demo\n");
    rat_entry_t *entries;
    int count;
    CHECK(rat_files(rat, "demo", &entries, &count, &err) == -1 &&
          contains(err.message, "damaged"));
    CHECK(install(rat, at("demo.rat"), 0, NULL, &err) == -1);
    rat_close(rat);
}

static void test_names(void)
{
    CHECK(rat_name_ok("lua"));
    CHECK(rat_name_ok("sdl3-demo"));
    CHECK(rat_name_ok("g++"));
    CHECK(rat_name_ok("4ad.x"));
    CHECK(!rat_name_ok(""));
    CHECK(!rat_name_ok("-x"));
    CHECK(!rat_name_ok("Lua"));
    CHECK(!rat_name_ok("a/b"));
    CHECK(!rat_name_ok("abcdefghijklmnopqrstuvwxyz0123456"));
}

/** print where the test stopped when something calls abort */
static void on_abort(int signal_number)
{
    (void)signal_number;
    void *frames[32];
    int count = backtrace(frames, 32);
    backtrace_symbols_fd(frames, count, 2);
    _exit(134);
}

int main(void)
{
    signal(SIGABRT, on_abort);
    setvbuf(stdout, NULL, _IONBF, 0); // the output before an abort is not lost
    snprintf(work, sizeof(work), "%s/work", getcwd(NULL, 0));
    rat_remove_tree(work);
    mkdir(work, 0755);

    test_names();
    test_good_package();
    test_bad_paths();
    test_bad_ratinfo();
    test_bad_archives();
    test_install_and_queries();
    test_verify();
    test_conflicts();
    test_remove();
    test_interrupted();
    test_lock_and_open();
    test_damaged_record();
    return hosttest_done("rat");
}
