#pragma once

/**
 * @file testutil.h
 * @brief the rat tests: the work folder, test packages, a test root, and
 *        the test groups of each file.
 */

#include "rat.h"
#include "tarball.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __x86_64__
#define ARCH "x86_64"
#else
#define ARCH "i686"
#endif

/** the data of bin/demo and share/demo/doc in make_demo */
extern const char *const LUA_TEXT;
extern const char *const DOC_TEXT;

/** the work folder, in the folder where the test runs */
extern char work[512];

/** keeps the last note, and counts them */
typedef struct
{
    char last[RAT_ERROR_MAX];
    int count;
} notes_t;

/** make an empty work folder. call it first */
void testutil_start(void);

/** a path in the work folder. the last 8 results stay correct */
const char *at(const char *rel);

/** a path in the test source folder (keys/test-public.pem) */
const char *source_path(const char *rel);

/** true if both strings are there and the same */
bool same(const char *a, const char *b);

/** true if part is in text */
bool contains(const char *text, const char *part);

/** a .RATINFO with the name and version, for any architecture */
void ratinfo_text(char *out, size_t size, const char *name, const char *version,
                  unsigned long installed_size);

/** start a package: open it and write .RATINFO */
gzFile start_package(const char *path, const char *name, const char *version);

/** start_package with a depends field (NULL for none) */
gzFile start_package_needing(const char *path, const char *name, const char *version,
                             const char *depends);

/**
 * the package <name>: bin/<name>, a link bin/<name>-link to it, and the
 * folder share/<name> with a document.
 */
void make_demo(const char *path, const char *name, const char *version);

/** make_demo with a depends field (NULL for none) */
void make_demo_needing(const char *path, const char *name, const char *version,
                       const char *depends);

/** write a text file */
void write_text(const char *path, const char *text);

/** true if the path is there (a link is not followed) */
bool exists(const char *path);

/**
 * a new root folder: bin (with bin/sh), etc/passwd and an empty rat
 * database. base.files lists them.
 */
void new_root(void);

/** copy a key file of keys/ into the keys folder of the test root */
void add_key(const char *name);

/** a note function that does nothing */
void ignore_note(void *context, const char *text);

/** a note function that fills a notes_t */
void keep_note(void *context, const char *text);

/** open the test root for writing; a failure is a failed check */
rat_t *open_root(void);

/** install a package file, with the notes in notes (may be NULL) */
int install(rat_t *rat, const char *file, unsigned flags, notes_t *notes, rat_error_t *err);

/** a package of the test repository */
typedef struct
{
    const char *name;
    const char *version;
    const char *depends; // the depends field, or NULL
} repo_package_t;

/**
 * a new repository in the work folder (repo/): a make_demo package for
 * each item, and an index with the sequence that the test key signs.
 */
void make_repo(unsigned sequence, const repo_package_t *packages, int count);

/** new_root, with the test key and a repos.conf for the repository */
void new_repo_root(void);

/** the test groups of the other test files; main in rat_test.c runs them */
void test_signatures(void);
void test_index(void);
void test_repository(void);
void test_versions(void);
void test_upgrades(void);
void test_depends(void);
