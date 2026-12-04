#pragma once

/**
 * @file internal.h
 * @brief the parts of librat that its source files share.
 */

#include "conf.h"
#include "rat.h"

#include <stdio.h>

/** the architecture of this machine, as packages name it */
#ifdef __x86_64__
#define RAT_MACHINE_ARCH "x86_64"
#else
#define RAT_MACHINE_ARCH "i686"
#endif

/** the most members in a package */
#define RAT_ENTRIES_MAX 65536

/** the longest description and licence */
#define RAT_TEXT_MAX 512

/** the folder of the public keys that sign the index, relative to the root */
#define RAT_KEYS_DIR "etc/rat/keys"

/** the largest .RATINFO */
#define RAT_RATINFO_MAX 65536

/** the size of a name in the stage folder: 'f', 64 hex digits, '\0' */
#define RAT_STAGE_NAME_MAX 66

struct rat
{
    char *root;      // the root folder without a '/' at the end ("" for "/")
    int lock_fd;     // -1 when not open for writing
    bool writable;
    bool pending;    // a query handle saw an interrupted change
    char recovered[RAT_ERROR_MAX];
};

/**
 * set the message of err (printf format).
 * @return -1, so a caller can write "return rat_fail(err, ...)".
 */
int rat_fail(rat_error_t *err, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

/** give a note to the caller (printf format); nothing when note is NULL */
void rat_say(rat_note_t note, void *context, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

/**
 * a path on the root: <root>/<rel>.
 * @return a string to free, or NULL (no memory).
 */
char *rat_path(const rat_t *rat, const char *rel);

/**
 * check a path of a package and make it the normal form: a "./" at the
 * start and a '/' at the end are removed.
 * @param out gets the normal form (RAT_PATH_MAX + 1 bytes).
 * @return NULL if the path is good, else the rule that it breaks.
 */
const char *rat_check_path(const char *path, char out[RAT_PATH_MAX + 1]);

/**
 * check the target of a symbolic link at path: relative, and inside the
 * package root when it is resolved from the folder of the link.
 * @return NULL if the target is good, else the rule that it breaks.
 */
const char *rat_check_link(const char *path, const char *target);

/** the SHA-256 as 64 hexadecimal digits and a '\0' */
void rat_hex(const uint8_t sha[32], char out[65]);

/** read 64 hexadecimal digits. @return 0, or -1 */
int rat_unhex(const char *text, uint8_t sha[32]);

/**
 * the SHA-256 and size of a file.
 * @return 0, or -1 with errno set.
 */
int rat_sha256_file(const char *path, uint8_t sha[32], uint64_t *size_out);

/**
 * read a whole file into memory, with a '\0' after it.
 * @param max the largest size that is read.
 * @return a buffer to free, or NULL with errno set (EFBIG past max).
 */
char *rat_read_file(const char *path, size_t max, size_t *size_out);

/**
 * write a file so that a crash leaves the old file or the new one: to
 * <path>.new, fsync, then rename.
 * @return 0, or -1 with errno set.
 */
int rat_write_file(const char *path, const void *data, size_t size, uint32_t mode);

/**
 * make a folder and the folders above it that are not there.
 * @return 0, or -1 with errno set.
 */
int rat_mkdirs(const char *path, uint32_t mode);

/**
 * remove a file, a link, or a folder with everything in it. it never
 * follows a symbolic link. a path that is not there is not an error.
 * @return 0, or -1 with errno set.
 */
int rat_remove_tree(const char *path);

/** a copy of a string, or NULL when there is no memory */
char *rat_strdup(const char *s);

/** release the members of an entry */
void rat_entry_clear(rat_entry_t *entry);

/**
 * fill info from the text of .RATINFO and check its fields.
 * @return 0, or -1.
 */
int rat_parse_info(const char *text, rat_info_t *info, rat_error_t *err);

/**
 * fill info from one section of a parsed file and check its fields.
 * @param where the place for messages: ".RATINFO" or "index.conf [lua]".
 * @return 0, or -1.
 */
int rat_info_from_conf(const conf_t *conf, const char *section, const char *where,
                       rat_info_t *info, rat_error_t *err);

/** a version: 1 to RAT_VERSION_MAX characters of 0-9 a-z A-Z . + ~ _ */
bool rat_version_ok(const char *version);

/** a text field: at most RAT_TEXT_MAX bytes, and no control characters */
bool rat_text_ok(const char *text);

/**
 * a whole number of decimal digits only, at most max.
 * @return 0, or -1.
 */
int rat_parse_number(const char *text, uint64_t max, uint64_t *out);

/** sort entries by path */
void rat_sort_entries(rat_entry_t *entries, int count);

/** compare two entries by path, for qsort and bsearch */
int rat_compare_entries(const void *a, const void *b);

/**
 * read and check a package file, as rat_package_read. with a stage
 * folder, also write each file and link there, under the name that
 * rat_stage_name gives for its path.
 * @param stage the stage folder (it must exist), or NULL.
 */
int rat_package_unpack(const char *path, const char *arch, const char *stage,
                       rat_package_t *package, rat_error_t *err);

/** the name of a path in the stage folder: 'f' and the SHA-256 of the path */
void rat_stage_name(const char *path, char out[RAT_STAGE_NAME_MAX]);

/** a list of operations that is being made */
typedef struct
{
    char *text; // the lines, each with a '\n'
    size_t used;
    size_t capacity;
} rat_txn_t;

void rat_txn_init(rat_txn_t *txn);
void rat_txn_free(rat_txn_t *txn);

/**
 * add one operation (printf format, without the '\n').
 * @return 0, or -1 (no memory).
 */
int rat_txn_add(rat_txn_t *txn, const char *format, ...) __attribute__((format(printf, 2, 3)));

/**
 * write the list and do it, then remove the list and the stage folder.
 * @param note a line that tells what the change is ("install lua 5.4.9-1").
 * @return 0, or -1. after -1 the list can still be there: the next
 *         rat_open for writing finishes it.
 */
int rat_txn_commit(rat_t *rat, rat_txn_t *txn, const char *note, rat_error_t *err);

/** true if the list of an interrupted change is there */
bool rat_txn_pending(const rat_t *rat);

/**
 * for the host tests only: when 0 or more, a transaction stops after
 * this number of operations, as if the power went off. -1 normally.
 */
extern int rat_test_stop_after;

/**
 * read the record of the files of a package (installed/<name>/files).
 * @return 0, or -1.
 */
int rat_read_files_record(const char *path, rat_entry_t **entries_out, int *count_out,
                          rat_error_t *err);

/**
 * the text of a files record.
 * @return a string to free, or NULL (no memory).
 */
char *rat_files_record_text(const rat_entry_t *entries, int count);

/**
 * finish the transaction of an earlier rat that stopped, or remove its
 * stage folder. rat->recovered gets a message when there was one.
 * @return 0, or -1.
 */
int rat_recover(rat_t *rat, rat_error_t *err);

/** the owners of all paths: the base image and the installed packages */
typedef struct
{
    const char *path;
    const char *owner; // the package name, or NULL for the base image
    char type;         // RAT_ENTRY_*, or 0 for a path of the base image
} rat_owned_t;

typedef struct
{
    rat_owned_t *items; // sorted by path; a folder can have more than one owner
    int count;
    char **strings;     // the memory of the paths and names
    int string_count;
} rat_owners_t;

/**
 * read base.files and the files records of every installed package.
 * @return 0, or -1.
 */
int rat_owners_load(rat_t *rat, rat_owners_t *owners, rat_error_t *err);

/** release the owners */
void rat_owners_free(rat_owners_t *owners);

/**
 * the owners of a path.
 * @param count_out gets how many there are (0 when none).
 * @return the first of them, or NULL.
 */
const rat_owned_t *rat_owners_find(const rat_owners_t *owners, const char *path, int *count_out);

/**
 * true if a path of a package is a settings file: a file under etc/. a
 * settings file that the person changed stays at an upgrade or a remove.
 */
bool rat_is_settings(const rat_entry_t *entry);

/** the end of the name that a new settings file gets when the person changed the old one */
#define RAT_NEW_SUFFIX ".ratnew"

/** true if the base image, or a package other than name, owns path */
bool rat_owned_by_other(const rat_owners_t *owners, const char *path, const char *name);

/** what is on the disk at the path of a file or link of an installed package */
typedef enum
{
    RAT_DISK_GONE,    // nothing is there
    RAT_DISK_SAME,    // the file or link of the record
    RAT_DISK_CHANGED, // other data, another link target, or another type
    RAT_DISK_FOLDER,  // a folder, which rat never removes as a file
} rat_disk_t;

/** compare a file or link of a record with the disk */
rat_disk_t rat_disk_state(const rat_t *rat, const rat_entry_t *entry);

/**
 * check a detached signature: ECDSA P-256 over the SHA-256 of the data,
 * in DER. one of the keys in <root>/etc/rat/keys must verify it.
 * @return 0 when the signature is good, or -1.
 */
int rat_signature_check(const rat_t *rat, const void *data, size_t size, const void *signature,
                        size_t signature_size, rat_error_t *err);

/**
 * read the text of index.conf and check every field. the signature must
 * be checked before.
 * @param arch the architecture that the index must be for.
 * @return 0, or -1.
 */
int rat_index_parse(const char *text, const char *arch, rat_index_t *index, rat_error_t *err);

/** release the strings of one package of an index */
void rat_remote_clear(rat_remote_t *remote);

/**
 * check that the depends of a package are installed, in a version that
 * is good enough.
 * @return 0, or -1 with the first missing depend in err.
 */
int rat_check_depends(rat_t *rat, const rat_info_t *info, rat_error_t *err);

/**
 * check that the installed packages can use a new version of a package:
 * each depend on it is satisfied by the version of info.
 * @return 0, or -1 with the first package that cannot use it in err.
 */
int rat_check_dependents(rat_t *rat, const rat_info_t *info, rat_error_t *err);

/**
 * the message for a name that the index does not have, with the names
 * that are near it ("did you mean").
 * @return -1.
 */
int rat_fail_missing(const rat_index_t *index, const char *name, rat_error_t *err);

/**
 * check that no installed package needs a package.
 * @return 0, or -1 with the packages that need it in err.
 */
int rat_check_needed(rat_t *rat, const char *name, rat_error_t *err);

/**
 * download a URL into a file. only https and file URLs are used, and a
 * redirect must go to https. on a failure the file is removed.
 * @param max_size the largest file that is accepted.
 * @param progress gets the progress (may be NULL).
 * @return 0, or -1.
 */
int rat_download(const char *url, const char *path, uint64_t max_size, rat_progress_t progress,
                 void *context, rat_error_t *err);
