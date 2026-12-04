/**
 * @file upgrade_test.c
 * @brief the rat tests: upgrades and downgrades of an installed package.
 *        the new version removes files and folders, changes a file into a
 *        folder, and is stopped after each operation. settings files that
 *        the person changed stay.
 */

#include "hosttest.h"
#include "internal.h"
#include "testutil.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/** version 1.0 of the package "up" */
static void make_up1(const char *path)
{
    gzFile gz = start_package(path, "up", "1.0");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/up", '0', 0755, "one\n", 4, NULL);
    tb_member(gz, "bin/up-link", '2', 0777, NULL, 0, "up");
    tb_member(gz, "bin/up-old", '0', 0755, "old\n", 4, NULL);
    tb_member(gz, "share", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "share/up", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "share/up/doc", '0', 0644, "doc 1\n", 6, NULL);
    tb_member(gz, "share/up/gone", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "share/up/gone/a", '0', 0644, "a\n", 2, NULL);
    tb_member(gz, "share/up/kind", '0', 0644, "a file\n", 7, NULL);
    tb_close(gz);
}

/**
 * version 2.0: bin/up-old and share/up/gone are not in it, bin/up-link
 * is a file, share/up/kind is a folder, and bin/up-new is new.
 */
static void make_up2(const char *path)
{
    gzFile gz = start_package(path, "up", "2.0");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/up", '0', 0755, "two\n", 4, NULL);
    tb_member(gz, "bin/up-link", '0', 0755, "now a file\n", 11, NULL);
    tb_member(gz, "bin/up-new", '0', 0755, "new\n", 4, NULL);
    tb_member(gz, "share", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "share/up", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "share/up/doc", '0', 0644, "doc 2\n", 6, NULL);
    tb_member(gz, "share/up/kind", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "share/up/kind/inside", '0', 0644, "inside\n", 7, NULL);
    tb_close(gz);
}

/** true if the file has the text */
static bool has_text(const char *path, const char *text)
{
    char *data = rat_read_file(path, 4096, NULL);
    bool result = data && strcmp(data, text) == 0;
    free(data);
    return result;
}

/** true if the installed version of "up" is the one given */
static bool up_version(rat_t *rat, const char *version)
{
    rat_info_t info;
    rat_error_t err;
    if (rat_info(rat, "up", &info, &err) != 0)
    {
        return false;
    }
    bool result = same(info.version, version);
    rat_info_free(&info);
    return result;
}

/** true if version 2.0 is installed and nothing of 1.0 is left */
static bool upgraded_well(rat_t *rat)
{
    rat_error_t err;
    int problems = -1;
    struct stat st;
    return up_version(rat, "2.0") &&
           rat_verify(rat, "up", NULL, NULL, &problems, &err) == 0 && problems == 0 &&
           has_text(at("root/bin/up"), "two\n") && has_text(at("root/bin/up-new"), "new\n") &&
           lstat(at("root/bin/up-link"), &st) == 0 && S_ISREG(st.st_mode) &&
           has_text(at("root/share/up/kind/inside"), "inside\n") &&
           !exists(at("root/bin/up-old")) && !exists(at("root/share/up/gone")) &&
           exists(at("root/bin/sh")) && !exists(at("root/" RAT_DB_DIR "/stage")) &&
           !exists(at("root/" RAT_DB_DIR "/transaction"));
}

/** true if version 1.0 is installed as it was */
static bool still_up1(rat_t *rat)
{
    rat_error_t err;
    int problems = -1;
    return up_version(rat, "1.0") &&
           rat_verify(rat, "up", NULL, NULL, &problems, &err) == 0 && problems == 0 &&
           !exists(at("root/" RAT_DB_DIR "/stage"));
}

static void test_upgrade(void)
{
    make_up1(at("up1.rat"));
    make_up2(at("up2.rat"));
    new_root();
    rat_t *rat = open_root();
    if (!rat)
    {
        return;
    }
    rat_error_t err;
    notes_t notes = {0};
    CHECK(install(rat, at("up1.rat"), 0, NULL, &err) == 0);
    // a file that the new version does not have, changed by the person
    write_text(at("root/bin/up-old"), "changed\n");
    CHECK(install(rat, at("up2.rat"), 0, &notes, &err) == 0);
    CHECK(notes.count == 1 && contains(notes.last, "/bin/up-old was changed"));
    CHECK(upgraded_well(rat));

    // an older version needs RAT_DOWNGRADE, and then removes what 2.0 added
    CHECK(install(rat, at("up1.rat"), 0, NULL, &err) == -1 &&
          contains(err.message, "up 2.0-1 is installed, which is newer than 1.0-1") &&
          contains(err.message, "--downgrade"));
    CHECK(upgraded_well(rat));
    CHECK(install(rat, at("up1.rat"), RAT_DOWNGRADE, NULL, &err) == -1 &&
          contains(err.message, "share/up/kind is a folder in up 2.0-1"));
    CHECK(upgraded_well(rat));
    rat_close(rat);
}

static void test_upgrade_refused(void)
{
    make_up1(at("up1.rat"));
    make_up2(at("up2.rat"));

    // a file of the new version that another package owns
    new_root();
    rat_t *rat = open_root();
    if (!rat)
    {
        return;
    }
    rat_error_t err;
    gzFile gz = start_package(at("other.rat"), "other", "1.0");
    tb_member(gz, "bin", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "bin/up-new", '0', 0755, "other\n", 6, NULL);
    tb_close(gz);
    CHECK(install(rat, at("up1.rat"), 0, NULL, &err) == 0);
    CHECK(install(rat, at("other.rat"), 0, NULL, &err) == 0);
    CHECK(install(rat, at("up2.rat"), 0, NULL, &err) == -1 &&
          contains(err.message, "/bin/up-new is already a file of the package other"));
    CHECK(still_up1(rat) && has_text(at("root/bin/up-new"), "other\n"));

    // a file of the new version that is on the disk and no package owns
    CHECK(rat_remove(rat, "other", 0, NULL, NULL, &err) == 0);
    write_text(at("root/bin/up-new"), "mine\n");
    CHECK(install(rat, at("up2.rat"), 0, NULL, &err) == -1 &&
          contains(err.message, "no package owns it"));
    CHECK(still_up1(rat) && has_text(at("root/bin/up-new"), "mine\n"));
    CHECK(install(rat, at("up2.rat"), RAT_FORCE, NULL, &err) == 0 && upgraded_well(rat));
    rat_close(rat);
}

static void test_upgrade_interrupted(void)
{
    make_up1(at("up1.rat"));
    make_up2(at("up2.rat"));
    // stop before each operation, until the upgrade has no more of them
    int stop = 0;
    for (; stop < 40; stop++)
    {
        new_root();
        rat_t *rat = open_root();
        if (!rat)
        {
            return;
        }
        rat_error_t err;
        CHECK(install(rat, at("up1.rat"), 0, NULL, &err) == 0);
        rat_test_stop_after = stop;
        int result = install(rat, at("up2.rat"), 0, NULL, &err);
        rat_test_stop_after = -1;
        rat_close(rat);
        if (result == 0)
        {
            break;
        }
        rat = open_root();
        if (!rat)
        {
            return;
        }
        CHECK(rat_recovered(rat) && contains(rat_recovered(rat), "upgrade up 1.0-1 to 2.0-1"));
        CHECK(upgraded_well(rat));
        rat_close(rat);
    }
    // a note, 3 removes, 1 rmdir, 1 mkdir, 6 moves and the record
    CHECK_EQ(stop, 12);
}

/** a package "conf" with settings files; version 2 changes main and plain */
static void make_conf(const char *path, const char *version)
{
    bool two = same(version, "2.0");
    gzFile gz = start_package(path, "conf", version);
    tb_member(gz, "etc", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "etc/conf", '5', 0755, NULL, 0, NULL);
    tb_member(gz, "etc/conf/main.conf", '0', 0644, two ? "a=2\n" : "a=1\n", 4, NULL);
    if (!two)
    {
        tb_member(gz, "etc/conf/old.conf", '0', 0644, "o\n", 2, NULL);
    }
    tb_member(gz, "etc/conf/plain.conf", '0', 0644, two ? "p2\n" : "p1\n", 3, NULL);
    tb_member(gz, "etc/conf/same.conf", '0', 0644, "s\n", 2, NULL);
    tb_close(gz);
}

static void test_settings(void)
{
    make_conf(at("conf1.rat"), "1.0");
    make_conf(at("conf2.rat"), "2.0");
    new_root();
    rat_t *rat = open_root();
    if (!rat)
    {
        return;
    }
    rat_error_t err;
    CHECK(install(rat, at("conf1.rat"), 0, NULL, &err) == 0);
    write_text(at("root/etc/conf/main.conf"), "mine\n");
    write_text(at("root/etc/conf/same.conf"), "mine s\n");
    write_text(at("root/etc/conf/old.conf"), "mine o\n");

    // a folder where the new main.conf goes is refused before a change
    mkdir(at("root/etc/conf/main.conf.ratnew"), 0755);
    CHECK(install(rat, at("conf2.rat"), 0, NULL, &err) == -1 &&
          contains(err.message, "main.conf.ratnew is a folder"));
    CHECK(has_text(at("root/etc/conf/plain.conf"), "p1\n"));
    rmdir(at("root/etc/conf/main.conf.ratnew"));

    notes_t notes = {0};
    CHECK(install(rat, at("conf2.rat"), 0, &notes, &err) == 0);
    CHECK(notes.count == 2);
    CHECK(has_text(at("root/etc/conf/main.conf"), "mine\n"));
    CHECK(has_text(at("root/etc/conf/main.conf.ratnew"), "a=2\n"));
    CHECK(has_text(at("root/etc/conf/same.conf"), "mine s\n"));
    CHECK(!exists(at("root/etc/conf/same.conf.ratnew")));
    CHECK(has_text(at("root/etc/conf/old.conf"), "mine o\n"));
    CHECK(has_text(at("root/etc/conf/plain.conf"), "p2\n"));

    // remove keeps the changed settings files and removes the others
    notes = (notes_t){0};
    CHECK(rat_remove(rat, "conf", 0, keep_note, &notes, &err) == 0);
    CHECK(notes.count == 2 && contains(notes.last, "same.conf was changed, so it stays"));
    CHECK(has_text(at("root/etc/conf/main.conf"), "mine\n"));
    CHECK(has_text(at("root/etc/conf/same.conf"), "mine s\n"));
    CHECK(!exists(at("root/etc/conf/plain.conf")));
    CHECK(!exists(at("root/etc/conf/main.conf.ratnew")));
    CHECK(exists(at("root/etc/passwd")));

    // an install again keeps the settings files that the remove kept
    notes = (notes_t){0};
    CHECK(install(rat, at("conf2.rat"), 0, &notes, &err) == 0);
    CHECK(notes.count == 2 && contains(notes.last, "same.conf stays as it is"));
    CHECK(has_text(at("root/etc/conf/main.conf"), "mine\n"));
    CHECK(has_text(at("root/etc/conf/main.conf.ratnew"), "a=2\n"));
    CHECK(has_text(at("root/etc/conf/same.conf.ratnew"), "s\n"));
    CHECK(has_text(at("root/etc/conf/plain.conf"), "p2\n"));

    // --force replaces them
    CHECK(rat_remove(rat, "conf", 0, NULL, NULL, &err) == 0);
    CHECK(!exists(at("root/etc/conf/main.conf.ratnew")));
    CHECK(!exists(at("root/etc/conf/same.conf.ratnew")));
    CHECK(install(rat, at("conf2.rat"), RAT_FORCE, NULL, &err) == 0);
    CHECK(has_text(at("root/etc/conf/main.conf"), "a=2\n"));
    rat_close(rat);
}

void test_upgrades(void)
{
    test_upgrade();
    test_upgrade_refused();
    test_upgrade_interrupted();
    test_settings();
}
