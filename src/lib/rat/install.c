/**
 * @file install.c
 * @brief librat: install a package file.
 *
 * the prepare step changes nothing outside var/lib/rat: it unpacks the
 * package into the stage folder, checks each path against the base
 * image, the other packages and the disk, and writes the new record into
 * the stage folder. then the transaction makes the folders, moves the
 * files and links into place, and moves the record to installed/.
 */

#include "internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "conf.h"

#ifdef __x86_64__
#define MACHINE_ARCH "x86_64"
#else
#define MACHINE_ARCH "i686"
#endif

/** the name of the owner of a path, for a message */
static const char *owner_text(const rat_owned_t *owned, char *buffer, size_t size)
{
    if (!owned->owner)
    {
        return "the base system";
    }
    snprintf(buffer, size, "the package %s", owned->owner);
    return buffer;
}

/**
 * check one entry against the owners and the disk.
 * @param replaced_out true when the entry replaces a file that no package
 *        owns (with RAT_FORCE).
 * @return 0, or -1 with the conflict in err.
 */
static int check_entry(rat_t *rat, const rat_owners_t *owners, const rat_entry_t *entry,
                       unsigned flags, bool *replaced_out, rat_error_t *err)
{
    *replaced_out = false;
    int count;
    const rat_owned_t *owned = rat_owners_find(owners, entry->path, &count);
    char buffer[64];
    for (int i = 0; i < count; i++)
    {
        // a folder can be shared; every other path has one owner
        bool both_folders = entry->type == RAT_ENTRY_DIR &&
                            (owned[i].type == RAT_ENTRY_DIR || owned[i].type == 0);
        if (!both_folders)
        {
            return rat_fail(err, "/%s is already a file of %s", entry->path,
                            owner_text(&owned[i], buffer, sizeof(buffer)));
        }
    }

    char *path = rat_path(rat, entry->path);
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    struct stat st;
    int found = lstat(path, &st);
    int e = errno;
    free(path);
    if (found != 0)
    {
        return e == ENOENT ? 0 : rat_fail(err, "cannot check /%s: %s", entry->path, strerror(e));
    }
    if (entry->type == RAT_ENTRY_DIR)
    {
        // a folder that is there is used as it is; anything else is in the way
        return S_ISDIR(st.st_mode)
                   ? 0
                   : rat_fail(err, "/%s is in the way: the package needs a folder there",
                              entry->path);
    }
    if (S_ISDIR(st.st_mode))
    {
        return rat_fail(err, "/%s is a folder: the package has a file there", entry->path);
    }
    if (!(flags & RAT_FORCE))
    {
        return rat_fail(err, "/%s is already there and no package owns it (--force replaces it)",
                        entry->path);
    }
    *replaced_out = true;
    return 0;
}

/** write installed/<name>/info and files into stage/record */
static int stage_record(rat_t *rat, const rat_package_t *package, rat_error_t *err)
{
    char *dir = rat_path(rat, RAT_DB_DIR "/stage/record");
    if (!dir || mkdir(dir, 0755) != 0)
    {
        int e = errno;
        free(dir);
        return rat_fail(err, "cannot make the record: %s", strerror(e));
    }

    char when[64];
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S UTC", &tm);
    conf_t *conf = conf_from_text(NULL, package->ratinfo);
    char *info = NULL;
    if (conf && conf_set(conf, "package", "installed", when) == 0)
    {
        info = conf_user_text(conf);
    }
    conf_free(conf);
    char *files = rat_files_record_text(package->entries, package->count);

    size_t n = strlen(dir) + 8;
    char *info_path = malloc(n);
    char *files_path = malloc(n);
    int result = 0;
    if (!info || !files || !info_path || !files_path)
    {
        result = rat_fail(err, "out of memory");
    }
    else
    {
        snprintf(info_path, n, "%s/info", dir);
        snprintf(files_path, n, "%s/files", dir);
        if (rat_write_file(info_path, info, strlen(info), 0644) != 0 ||
            rat_write_file(files_path, files, strlen(files), 0644) != 0)
        {
            result = rat_fail(err, "cannot write the record: %s", strerror(errno));
        }
    }
    free(info);
    free(files);
    free(info_path);
    free(files_path);
    free(dir);
    return result;
}

/** fail if the package is installed already */
static int check_not_installed(rat_t *rat, const rat_info_t *info, rat_error_t *err)
{
    rat_info_t old;
    rat_error_t ignored;
    if (rat_info(rat, info->name, &old, &ignored) != 0)
    {
        return 0;
    }
    int result;
    if (strcmp(old.version, info->version) == 0 && old.release == info->release)
    {
        result = rat_fail(err, "%s %s-%ld is already installed", info->name, info->version,
                          info->release);
    }
    else
    {
        result = rat_fail(err, "%s %s-%ld is installed; remove it first to install %s-%ld",
                          info->name, old.version, old.release, info->version, info->release);
    }
    rat_info_free(&old);
    return result;
}

/** the list of operations of the install */
static int make_list(rat_t *rat, const rat_package_t *package, rat_txn_t *txn, rat_error_t *err)
{
    for (int i = 0; i < package->count; i++)
    {
        const rat_entry_t *entry = &package->entries[i];
        int added;
        if (entry->type == RAT_ENTRY_DIR)
        {
            // only a folder that is not there; an existing one keeps its mode
            char *path = rat_path(rat, entry->path);
            struct stat st;
            bool there = path && lstat(path, &st) == 0;
            free(path);
            added = there ? 0 : rat_txn_add(txn, "mkdir %04o %s", (unsigned)entry->mode,
                                            entry->path);
        }
        else
        {
            char name[RAT_STAGE_NAME_MAX];
            rat_stage_name(entry->path, name);
            added = rat_txn_add(txn, "move %s %s", name, entry->path);
        }
        if (added != 0)
        {
            return rat_fail(err, "out of memory");
        }
    }
    return rat_txn_add(txn, "record %s", package->info.name) == 0
               ? 0
               : rat_fail(err, "out of memory");
}

int rat_install_file(rat_t *rat, const char *path, unsigned flags, rat_note_t note,
                     void *context, rat_error_t *err)
{
    if (!rat->writable)
    {
        return rat_fail(err, "the root is open for queries only");
    }
    char *stage = rat_path(rat, RAT_DB_DIR "/stage");
    if (!stage)
    {
        return rat_fail(err, "out of memory");
    }
    if (rat_remove_tree(stage) != 0 || mkdir(stage, 0700) != 0)
    {
        int e = errno;
        free(stage);
        return rat_fail(err, "cannot make the stage folder: %s", strerror(e));
    }

    rat_package_t package;
    rat_owners_t owners = {0};
    rat_txn_t txn;
    rat_txn_init(&txn);
    int result = -1;
    if (rat_package_unpack(path, MACHINE_ARCH, stage, &package, err) != 0)
    {
        goto clean_stage;
    }
    if (check_not_installed(rat, &package.info, err) != 0 ||
        rat_owners_load(rat, &owners, err) != 0)
    {
        goto clean_package;
    }
    for (int i = 0; i < package.count; i++)
    {
        bool replaced;
        if (check_entry(rat, &owners, &package.entries[i], flags, &replaced, err) != 0)
        {
            goto clean_package;
        }
        if (replaced)
        {
            rat_say(note, context, "replaced /%s, which no package owned", package.entries[i].path);
        }
    }
    if (stage_record(rat, &package, err) != 0 || make_list(rat, &package, &txn, err) != 0)
    {
        goto clean_package;
    }

    char what[RAT_NAME_MAX + RAT_VERSION_MAX + 40];
    snprintf(what, sizeof(what), "install %s %s-%ld", package.info.name, package.info.version,
             package.info.release);
    result = rat_txn_commit(rat, &txn, what, err);
    rat_txn_free(&txn);
    rat_owners_free(&owners);
    rat_package_free(&package);
    free(stage);
    return result;

clean_package:
    rat_txn_free(&txn);
    rat_owners_free(&owners);
    rat_package_free(&package);
clean_stage:
    rat_remove_tree(stage);
    free(stage);
    return result;
}
