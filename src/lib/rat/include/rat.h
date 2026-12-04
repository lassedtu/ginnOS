#pragma once

/**
 * @file rat.h
 * @brief librat: the package manager of ginnOS. the rat command and other
 *        programs install, remove and inspect packages through it.
 *
 * a package is a ustar archive, compressed with gzip, with the name
 * <name>-<version>-<release>-<arch>.rat. its first member is .RATINFO (a
 * libconf file with a [package] section); the other members are folders,
 * files and symbolic links, with paths relative to the root folder.
 *
 * every call works on a root folder: "/" on a running system, or another
 * folder (a test, or an image that is not running). the database is in
 * <root>/var/lib/rat. a change (install, remove) is a transaction: rat
 * checks everything and unpacks into a stage folder first, then writes a
 * list of operations and does them. if the change stops (a power cut),
 * the next rat_open for writing does the rest of the list.
 *
 * a function that can fail returns 0 or -1. on -1, the rat_error_t has a
 * message for a person, without "rat:" at its start.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RAT_NAME_MAX    32  // the longest package name
#define RAT_VERSION_MAX 32  // the longest version
#define RAT_ARCH_MAX    7   // "i686", "x86_64" or "any"
#define RAT_PATH_MAX    255 // the longest path in a package
#define RAT_ERROR_MAX   512
#define RAT_DEPENDS_MAX 64  // the most packages that one package can need

/** the database folder, relative to the root */
#define RAT_DB_DIR "var/lib/rat"

/** a message about a failure */
typedef struct
{
    char message[RAT_ERROR_MAX];
} rat_error_t;

/** the types of the members of a package */
typedef enum
{
    RAT_ENTRY_FILE = 'f',
    RAT_ENTRY_DIR = 'd',
    RAT_ENTRY_LINK = 'l',
} rat_entry_type_t;

/** a folder, file or symbolic link of a package */
typedef struct
{
    char *path;        // relative to the root, without a '/' at the start or end
    char type;         // a rat_entry_type_t
    uint32_t mode;     // the permission bits (0 to 0777)
    uint64_t size;     // RAT_ENTRY_FILE: the size in bytes
    uint8_t sha256[32]; // RAT_ENTRY_FILE: the SHA-256 of the data
    char *target;      // RAT_ENTRY_LINK: the target of the link
} rat_entry_t;

/**
 * a package that another package needs: a name, and the oldest version
 * that is good enough. in .RATINFO and in the index the field is a list
 * with commas:
 *
 *     depends = zlib, lua (>= 5.4), ca-certificates (>= 2026.01-2)
 *
 * a version without "-release" accepts each release of the version.
 */
typedef struct
{
    char name[RAT_NAME_MAX + 1];
    char version[RAT_VERSION_MAX + 1]; // "" when each version is good enough
    long release;                      // 0 when each release of the version is good enough
} rat_depend_t;

/** the fields of .RATINFO */
typedef struct
{
    char name[RAT_NAME_MAX + 1];
    char version[RAT_VERSION_MAX + 1];
    long release;
    char arch[RAT_ARCH_MAX + 1];
    char *description;
    char *licence;
    uint64_t installed_size; // bytes, the sum of the file sizes at most
    char *installed;         // an installed package: the UTC time of the install
    rat_depend_t *depends;   // the packages it needs, in the order of the field
    int depend_count;
    bool as_depend;          // an installed package: only other packages need it
} rat_info_t;

/** a package file that was read and checked */
typedef struct
{
    rat_info_t info;
    rat_entry_t *entries; // sorted by path
    int count;
    char *ratinfo;        // the text of .RATINFO
} rat_package_t;

/** a package of the index of the repository */
typedef struct
{
    rat_info_t info;    // installed is NULL
    char *file;         // the file name: <name>-<version>-<release>-<arch>.rat
    uint64_t size;      // the size of the file in bytes
    uint8_t sha256[32]; // the SHA-256 of the file
} rat_remote_t;

/** the index of the repository, after its signature was checked */
typedef struct
{
    rat_remote_t *packages; // sorted by name
    int count;
    uint64_t sequence;      // a larger number for each new index
    char generated[11];     // the day the index was made: "YYYY-MM-DD"
    int64_t generated_days; // the same day, as days from 1970-01-01
} rat_index_t;

/** what rat_update did */
typedef struct
{
    uint64_t old_sequence; // the sequence of the index before, or 0
    uint64_t sequence;     // the sequence of the new index
    int count;             // the packages in the new index
    char generated[11];    // the day the new index was made
} rat_update_t;

/** an installed package that the index has in a newer version */
typedef struct
{
    rat_info_t installed;       // the installed version
    const rat_remote_t *remote; // the newer version, in the index
} rat_upgradable_t;

/** a package that rat_resolve puts in the order of the installs */
typedef struct
{
    const rat_remote_t *remote; // the version of the index, which the step installs
    bool installed;             // another version is installed now
    bool as_depend;             // no name of the list asked for it: only other packages need it
} rat_step_t;

/** an open root folder */
typedef struct rat rat_t;

/** a function that gets the notes of a change (one line, without '\n') */
typedef void (*rat_note_t)(void *context, const char *text);

/**
 * a function that gets the progress of a download.
 * @param file the name of the file.
 * @param total the size in bytes, or 0 while it is not known.
 */
typedef void (*rat_progress_t)(void *context, const char *file, uint64_t done, uint64_t total);

/** rat_install_file: replace files that exist and that no package owns */
#define RAT_FORCE 0x1

/** rat_install_file: replace an installed package with an older version */
#define RAT_DOWNGRADE 0x2

/**
 * rat_install_file, rat_remove: do not check the depends. without it, a
 * package whose depends are not installed is refused, and so are a
 * version that an installed package cannot use and the remove of a
 * package that an installed package needs.
 */
#define RAT_NODEPS 0x4

/**
 * rat_install_file: the package is installed because another package
 * needs it. a new install is marked so; an installed package keeps its
 * mark. without it, the package is marked as one that the person asked
 * for.
 */
#define RAT_DEPEND 0x8

/**
 * open a root folder.
 * @param root the root folder; "/" on a running system.
 * @param write true to change packages: takes the lock (one writer at a
 *        time), and finishes or removes an interrupted change. false for
 *        queries: no lock.
 * @return the handle, or NULL (err has the reason).
 */
rat_t *rat_open(const char *root, bool write, rat_error_t *err);

/** close the handle and release the lock. */
void rat_close(rat_t *rat);

/**
 * what rat_open did with an interrupted change.
 * @return a message, or NULL if there was none.
 */
const char *rat_recovered(const rat_t *rat);

/**
 * true if a handle opened for queries saw an interrupted change, which
 * the next rat_open for writing finishes. the queries can then show a
 * state between the old one and the new one.
 */
bool rat_pending(const rat_t *rat);

/**
 * read and check a package file. nothing is written.
 * @param arch the architecture the package must have ("any" also
 *        matches), or NULL for every architecture.
 * @return 0, or -1 if the file is not a correct package.
 */
int rat_package_read(const char *path, const char *arch, rat_package_t *package,
                     rat_error_t *err);

/** release the memory of a package (not the struct itself). */
void rat_package_free(rat_package_t *package);

/**
 * install a package file. when an older version of the package is
 * installed, upgrade it: the files of the old version that the new one
 * does not have go, in the same change. the same version is refused.
 * @param flags RAT_FORCE, RAT_DOWNGRADE (accept an older version than
 *        the installed one), RAT_NODEPS, RAT_DEPEND, or 0.
 * @param note gets a line for each thing the person must know (may be NULL).
 * @return 0, or -1 with nothing changed.
 */
int rat_install_file(rat_t *rat, const char *path, unsigned flags, rat_note_t note,
                     void *context, rat_error_t *err);

/**
 * remove an installed package: its files, its links, and its folders that
 * are then empty and that the base or another package does not use. a
 * package that an installed package needs is refused.
 * @param flags RAT_NODEPS (remove it also when other packages need it), or 0.
 * @param note gets a line for each file that was changed after the install.
 * @return 0, or -1 with nothing changed.
 */
int rat_remove(rat_t *rat, const char *name, unsigned flags, rat_note_t note, void *context,
               rat_error_t *err);

/**
 * the installed packages, sorted by name.
 * @param infos_out gets an array to free with rat_infos_free.
 * @return 0, or -1.
 */
int rat_list(rat_t *rat, rat_info_t **infos_out, int *count_out, rat_error_t *err);

/**
 * the fields of an installed package.
 * @return 0, or -1 (also when it is not installed).
 */
int rat_info(rat_t *rat, const char *name, rat_info_t *info_out, rat_error_t *err);

/**
 * the folders, files and links of an installed package, sorted by path.
 * @param entries_out gets an array to free with rat_entries_free.
 * @return 0, or -1.
 */
int rat_files(rat_t *rat, const char *name, rat_entry_t **entries_out, int *count_out,
              rat_error_t *err);

/**
 * change the mark of an installed package: installed because the person
 * asked for it, or only because other packages need it.
 * @return 0, or -1 (also when it is not installed).
 */
int rat_set_reason(rat_t *rat, const char *name, bool as_depend, rat_error_t *err);

/**
 * which package owns a path.
 * @param path an absolute path on the root, as "/usr/bin/lua".
 * @param name_out gets the package name, or "" when the base image owns
 *        the path.
 * @return 0, or -1 when nothing owns it.
 */
int rat_owner(rat_t *rat, const char *path, char name_out[RAT_NAME_MAX + 1], rat_error_t *err);

/**
 * compare the files of an installed package with the record: a missing
 * file, another type, other permissions, other data.
 * @param note gets one line for each difference.
 * @param problems_out gets the number of differences.
 * @return 0, or -1 (the package is not installed).
 */
int rat_verify(rat_t *rat, const char *name, rat_note_t note, void *context, int *problems_out,
               rat_error_t *err);

/**
 * true if the root folder is the root image in RAM (from /proc/mounts):
 * a change is then lost at the next boot. always false for a root other
 * than "/".
 */
bool rat_root_in_ram(const rat_t *rat);

/**
 * true if a version is good enough for a depend: it is the version of
 * the depend or newer.
 */
bool rat_depend_satisfied(const rat_depend_t *depend, const char *version, long release);

/**
 * the text of a depend: "lua", or "lua (>= 5.4)".
 * @param out gets the text; RAT_NAME_MAX + RAT_VERSION_MAX + 32 bytes are enough.
 */
void rat_depend_text(const rat_depend_t *depend, char *out, size_t size);

/** release the strings of an info (not the struct itself). */
void rat_info_free(rat_info_t *info);

/** release an array from rat_list. */
void rat_infos_free(rat_info_t *infos, int count);

/** release an array from rat_files. */
void rat_entries_free(rat_entry_t *entries, int count);

/**
 * check a package name: 1 to RAT_NAME_MAX characters of a-z, 0-9, '-',
 * '+' and '.', the first a letter or a digit.
 */
bool rat_name_ok(const char *name);

/**
 * compare two versions of a package: first the versions, with the rules
 * of Debian (digit runs as numbers, '~' before everything), then the
 * releases.
 * @return -1 when a is older than b, 0 when they are the same, 1 when a
 *         is newer.
 */
int rat_version_compare(const char *version_a, long release_a, const char *version_b,
                        long release_b);

/** release the memory of an index (not the struct itself). */
void rat_index_free(rat_index_t *index);

/**
 * a package of the index by name.
 * @return the package, or NULL if the index does not have it.
 */
const rat_remote_t *rat_index_find(const rat_index_t *index, const char *name);

/**
 * true if word is in the name or the description of the package, without
 * a difference between capitals and small letters.
 */
bool rat_remote_matches(const rat_remote_t *remote, const char *word);

/**
 * the names in the index that are near a name that it does not have, for
 * a "did you mean" message: one or two letters different, or a name that
 * contains it.
 * @param names_out gets pointers into the index.
 * @return the number of names, at most max.
 */
int rat_index_similar(const rat_index_t *index, const char *name, const char **names_out,
                      int max);

/**
 * get the index of the repository (the url for this architecture in
 * <root>/etc/rat/repos.conf) and its signature, check them, and keep
 * them. an index with a bad signature, or older than the one rat has, is
 * refused and the old one stays.
 * @param progress gets the progress of the download (may be NULL).
 * @return 0, or -1.
 */
int rat_update(rat_t *rat, rat_progress_t progress, void *context, rat_update_t *result_out,
               rat_error_t *err);

/**
 * read the index that rat_update kept, and check its signature again.
 * @param index gets the index; free it with rat_index_free.
 * @return 0, or -1 (also when there is no index yet).
 */
int rat_index_load(rat_t *rat, rat_index_t *index, rat_error_t *err);

/**
 * install or upgrade a package of the index: download it into the
 * cache, check its size and SHA-256 against the index, then install it as
 * rat_install_file does. the file leaves the cache after the install.
 * a package that has the version of the index is refused before the
 * download.
 * @param flags RAT_FORCE, RAT_DOWNGRADE, RAT_NODEPS, RAT_DEPEND, or 0.
 * @param note gets the notes of the install (may be NULL).
 * @param progress gets the progress of the download (may be NULL).
 * @param context goes to note and to progress.
 * @return 0, or -1 with nothing changed.
 */
int rat_install_name(rat_t *rat, const char *name, unsigned flags, rat_note_t note,
                     rat_progress_t progress, void *context, rat_error_t *err);

/**
 * the installed packages that the index has in a newer version, sorted
 * by name. a package that is not in the index is not in the list.
 * @param items_out gets an array to free with rat_upgradables_free; its
 *        remote pointers point into the index, so free it first.
 * @return 0, or -1.
 */
int rat_upgradable(rat_t *rat, const rat_index_t *index, rat_upgradable_t **items_out,
                   int *count_out, rat_error_t *err);

/**
 * the installs that put packages of the index on the root, with the
 * packages that they need: each package comes after the packages that
 * it needs. a depend that an installed version satisfies gets no step.
 * a named package always gets a step, also when it is installed.
 * @param names the packages that the person asked for.
 * @param steps_out gets an array to free with rat_steps_free; its remote
 *        pointers point into the index, so free it first.
 * @return 0, or -1: a name or a depend that the index does not have, a
 *         version in the index that is too old, or packages that need
 *         each other in a circle.
 */
int rat_resolve(rat_t *rat, const rat_index_t *index, const char *const *names, int count,
                rat_step_t **steps_out, int *count_out, rat_error_t *err);

/**
 * the installed packages that nothing needs now: those marked as a
 * depend that no package that the person asked for needs, directly or
 * through other packages. sorted by name.
 * @param infos_out gets an array to free with rat_infos_free.
 * @return 0, or -1.
 */
int rat_unneeded(rat_t *rat, rat_info_t **infos_out, int *count_out, rat_error_t *err);

/** release an array from rat_resolve. */
void rat_steps_free(rat_step_t *steps);

/** release an array from rat_upgradable. */
void rat_upgradables_free(rat_upgradable_t *items, int count);

/**
 * remove the downloaded files of the cache.
 * @param freed_out gets the bytes that were freed.
 * @return 0, or -1.
 */
int rat_clean(rat_t *rat, uint64_t *freed_out, rat_error_t *err);
