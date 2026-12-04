/**
 * @file testutil.c
 * @brief the rat tests: the helpers that all test files share.
 */

#include "testutil.h"

#include "hosttest.h"
#include "internal.h"
#include "signer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *const LUA_TEXT = "print('hello')\n";
const char *const DOC_TEXT = "the licence\n";

bool same(const char *a, const char *b)
{
    return a && b && strcmp(a, b) == 0;
}

bool contains(const char *text, const char *part)
{
    return strstr(text, part) != NULL;
}

/** a .RATINFO with the name and version, for any architecture */
void ratinfo_text(char *out, size_t size, const char *name, const char *version,
                         unsigned long installed_size)
{
    snprintf(out, size,
             "[package]\nname = %s\nversion = %s\nrelease = 1\narch = any\n"
             "description = A test package\nlicence = MIT\ninstalled_size = %lu\n",
             name, version, installed_size);
}

/** start a package: open it and write .RATINFO */
gzFile start_package(const char *path, const char *name, const char *version)
{
    return start_package_needing(path, name, version, NULL);
}

gzFile start_package_needing(const char *path, const char *name, const char *version,
                             const char *depends)
{
    char info[1024];
    ratinfo_text(info, sizeof(info), name, version, 100000);
    if (depends)
    {
        size_t n = strlen(info);
        snprintf(info + n, sizeof(info) - n, "depends = %s\n", depends);
    }
    gzFile gz = tb_open(path);
    tb_member(gz, ".RATINFO", '0', 0644, info, strlen(info), NULL);
    return gz;
}

/**
 * the package "demo": bin/demo, a link bin/demo-link to it, and the
 * folder share/demo with a document.
 */
void make_demo(const char *path, const char *name, const char *version)
{
    make_demo_needing(path, name, version, NULL);
}

void make_demo_needing(const char *path, const char *name, const char *version,
                       const char *depends)
{
    gzFile gz = start_package_needing(path, name, version, depends);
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

char work[512];

/** a path in the work folder */
const char *at(const char *rel)
{
    static char paths[8][768];
    static int next;
    char *path = paths[next++ % 8];
    snprintf(path, sizeof(paths[0]), "%s/%s", work, rel);
    return path;
}

void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f)
    {
        fputs(text, f);
        fclose(f);
    }
}

bool exists(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0;
}

/**
 * a new root folder: bin (with bin/sh), etc/passwd and an empty rat
 * database. base.files lists them.
 */
void new_root(void)
{
    rat_remove_tree(at("root"));
    rat_mkdirs(at("root/" RAT_DB_DIR "/installed"), 0755);
    mkdir(at("root/bin"), 0755);
    mkdir(at("root/etc"), 0755);
    write_text(at("root/bin/sh"), "base shell\n");
    write_text(at("root/etc/passwd"), "root\n");
    write_text(at("root/" RAT_DB_DIR "/base.files"), "# base\nbin\nbin/sh\netc\netc/passwd\n");
}

void ignore_note(void *context, const char *text)
{
    (void)context;
    (void)text;
}


void keep_note(void *context, const char *text)
{
    notes_t *notes = context;
    snprintf(notes->last, sizeof(notes->last), "%s", text);
    notes->count++;
}

/** open the test root for writing */
rat_t *open_root(void)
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

int install(rat_t *rat, const char *file, unsigned flags, notes_t *notes, rat_error_t *err)
{
    return rat_install_file(rat, file, flags, notes ? keep_note : ignore_note, notes, err);
}

void testutil_start(void)
{
    char *cwd = getcwd(NULL, 0);
    snprintf(work, sizeof(work), "%s/work", cwd ? cwd : ".");
    free(cwd);
    rat_remove_tree(work);
    mkdir(work, 0755);
}

const char *source_path(const char *rel)
{
    static char paths[4][768];
    static int next;
    char *path = paths[next++ % 4];
    snprintf(path, sizeof(paths[0]), "%s/%s", TEST_DIR, rel);
    return path;
}

void add_key(const char *name)
{
    char rel[128];
    snprintf(rel, sizeof(rel), "keys/%s", name);
    size_t size;
    char *text = rat_read_file(source_path(rel), 8192, &size);
    CHECK(text != NULL);
    if (text)
    {
        snprintf(rel, sizeof(rel), "root/" RAT_KEYS_DIR "/%s", name);
        write_text(at(rel), text);
        free(text);
    }
}

/** the index section of a package file in the repository */
static void section_text(char *out, size_t size, const repo_package_t *package,
                         const char *file)
{
    const char *name = package->name;
    const char *version = package->version;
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
    if (package->depends)
    {
        size_t n = strlen(out);
        snprintf(out + n, size - n, "depends = %s\n", package->depends);
    }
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

void make_repo(unsigned sequence, const repo_package_t *packages, int count)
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
        make_demo_needing(at(rel), packages[i].name, packages[i].version, packages[i].depends);
        char section[1024];
        section_text(section, sizeof(section), &packages[i], file);
        used += snprintf(text + used, sizeof(text) - (size_t)used, "\n%s", section);
    }
    sign_index(text);
}

void new_repo_root(void)
{
    new_root();
    rat_mkdirs(at("root/" RAT_KEYS_DIR), 0755);
    add_key("test-public.pem");
    char text[1024];
    snprintf(text, sizeof(text), "[" ARCH "]\nurl = file://%s/\n", at("repo"));
    write_text(at("root/etc/rat/repos.conf"), text);
}
