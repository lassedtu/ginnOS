/**
 * @file install.c
 * @brief librat: install a package file, or upgrade an installed package
 *        with it.
 *
 * the prepare step changes nothing outside var/lib/rat: it unpacks the
 * package into the stage folder, checks each path against the base
 * image, the other packages and the disk, and writes the new record into
 * the stage folder. then the transaction removes the files and folders
 * of the old version that the new one does not have, makes the folders,
 * moves the files and links into place (a rename replaces a file of the
 * old version), and puts the record in place of the old one.
 *
 * a settings file (under etc/) that the person changed stays. when the
 * new version changes it too, the new file goes next to it, with the
 * name <path>.ratnew. a settings file that no package owns (a remove
 * kept it) stays in the same way, unless RAT_FORCE.
 */

#include "internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "conf.h"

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

/** the installed version of a package that is upgraded */
typedef struct
{
    bool installed; // false: a new install, and the other fields are empty
    rat_info_t info;
    rat_entry_t *entries; // sorted by path
    int count;
} old_t;

/** the entry of the old version at a path, or NULL */
static const rat_entry_t *old_entry(const old_t *old, const char *path)
{
    if (old->count == 0)
    {
        return NULL;
    }
    rat_entry_t key = {.path = (char *)path};
    return bsearch(&key, old->entries, (size_t)old->count, sizeof(key), rat_compare_entries);
}

/** the entry of the new package at a path, or NULL */
static const rat_entry_t *new_entry(const rat_package_t *package, const char *path)
{
    rat_entry_t key = {.path = (char *)path};
    return bsearch(&key, package->entries, (size_t)package->count, sizeof(key),
                   rat_compare_entries);
}

/**
 * check one entry against the owners and the disk.
 * @param replaced_out true when the entry replaces a file that no package
 *        owns (with RAT_FORCE).
 * @return 0, or -1 with the conflict in err.
 */
static int check_entry(rat_t *rat, const rat_owners_t *owners, const old_t *old,
                       const rat_entry_t *entry, unsigned flags, bool *replaced_out,
                       rat_error_t *err)
{
    *replaced_out = false;
    int count;
    const rat_owned_t *owned = rat_owners_find(owners, entry->path, &count);
    char buffer[64];
    for (int i = 0; i < count; i++)
    {
        if (old->installed && owned[i].owner && strcmp(owned[i].owner, old->info.name) == 0)
        {
            continue; // the old version of the same package
        }
        // a folder can be shared; every other path has one owner
        bool both_folders = entry->type == RAT_ENTRY_DIR &&
                            (owned[i].type == RAT_ENTRY_DIR || owned[i].type == 0);
        if (!both_folders)
        {
            return rat_fail(err, "/%s is already a file of %s", entry->path,
                            owner_text(&owned[i], buffer, sizeof(buffer)));
        }
    }

    const rat_entry_t *was = old_entry(old, entry->path);
    if (was && was->type == RAT_ENTRY_DIR && entry->type != RAT_ENTRY_DIR)
    {
        // the folder can have other files in it, so rat does not remove it
        return rat_fail(err, "/%s is a folder in %s %s-%ld and not in the new version; remove "
                             "the package first, then install the new version",
                        entry->path, old->info.name, old->info.version, old->info.release);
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
        // ENOTDIR: a folder above is a file of the old version, which goes
        // first. the package has all its folders, and they come before the
        // path, so any other file there was refused already
        return e == ENOENT || e == ENOTDIR
                   ? 0
                   : rat_fail(err, "cannot check /%s: %s", entry->path, strerror(e));
    }
    if (entry->type == RAT_ENTRY_DIR)
    {
        // a folder that is there is used as it is; a file of the old version
        // is removed first; anything else is in the way
        return S_ISDIR(st.st_mode) || was
                   ? 0
                   : rat_fail(err, "/%s is in the way: the package needs a folder there",
                              entry->path);
    }
    if (S_ISDIR(st.st_mode))
    {
        return rat_fail(err, "/%s is a folder: the package has a file there", entry->path);
    }
    if (was)
    {
        return 0; // a file or link of the old version, which the new one replaces
    }
    if (rat_is_settings(entry) && S_ISREG(st.st_mode) && !(flags & RAT_FORCE))
    {
        return 0; // a settings file that a remove kept: it stays, see find_place
    }
    if (!(flags & RAT_FORCE))
    {
        return rat_fail(err, "/%s is already there and no package owns it (--force replaces it)",
                        entry->path);
    }
    *replaced_out = true;
    return 0;
}

/**
 * write installed/<name>/info and files into stage/record.
 * @param as_depend true when only other packages need the package.
 */
static int stage_record(rat_t *rat, const rat_package_t *package, bool as_depend,
                        rat_error_t *err)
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
    if (conf && conf_set(conf, "package", "installed", when) == 0 &&
        conf_set(conf, "package", "reason", as_depend ? "depend" : "user") == 0)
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

/**
 * find the installed version of the package. the same version is
 * refused; an older new version needs RAT_DOWNGRADE.
 * @param old gets the installed version, or no entries when there is none.
 */
static int check_installed(rat_t *rat, const rat_info_t *info, unsigned flags, old_t *old,
                           rat_error_t *err)
{
    memset(old, 0, sizeof(*old));
    rat_error_t ignored;
    if (rat_info(rat, info->name, &old->info, &ignored) != 0)
    {
        return 0;
    }
    int order = rat_version_compare(info->version, info->release, old->info.version,
                                    old->info.release);
    int result = 0;
    if (order == 0)
    {
        result = rat_fail(err, "%s %s-%ld is already installed", info->name, info->version,
                          info->release);
    }
    else if (order < 0 && !(flags & RAT_DOWNGRADE))
    {
        result = rat_fail(err, "%s %s-%ld is installed, which is newer than %s-%ld "
                               "(--downgrade installs the older version)",
                          info->name, old->info.version, old->info.release, info->version,
                          info->release);
    }
    else
    {
        result = rat_files(rat, info->name, &old->entries, &old->count, err);
        old->installed = result == 0;
    }
    if (result != 0)
    {
        rat_info_free(&old->info);
        memset(old, 0, sizeof(*old));
    }
    return result;
}

/** release the installed version */
static void old_free(old_t *old)
{
    if (old->installed)
    {
        rat_entries_free(old->entries, old->count);
        rat_info_free(&old->info);
    }
    memset(old, 0, sizeof(*old));
}

/**
 * the operations that remove what the old version has and the new one
 * does not: its files and links first, then its folders that are empty
 * and that nothing else uses, the deepest first.
 */
static int remove_old(rat_t *rat, const rat_package_t *package, const old_t *old,
                      const rat_owners_t *owners, rat_txn_t *txn, rat_note_t note, void *context)
{
    for (int i = 0; i < old->count; i++)
    {
        const rat_entry_t *was = &old->entries[i];
        const rat_entry_t *now = new_entry(package, was->path);
        if (was->type == RAT_ENTRY_DIR || (now && now->type != RAT_ENTRY_DIR))
        {
            continue; // a folder, or a path that a rename replaces
        }
        rat_disk_t state = rat_disk_state(rat, was);
        if (state == RAT_DISK_CHANGED && rat_is_settings(was))
        {
            rat_say(note, context, "/%s was changed, so it stays; the new version does not use it",
                    was->path);
            continue;
        }
        if (state == RAT_DISK_CHANGED)
        {
            rat_say(note, context, "/%s was changed after the install; it is removed too",
                    was->path);
        }
        if ((state == RAT_DISK_SAME || state == RAT_DISK_CHANGED) &&
            rat_txn_add(txn, "remove %s", was->path) != 0)
        {
            return -1;
        }
    }
    for (int i = old->count - 1; i >= 0; i--)
    {
        const rat_entry_t *was = &old->entries[i];
        const rat_entry_t *now = new_entry(package, was->path);
        if (was->type == RAT_ENTRY_DIR && !now &&
            !rat_owned_by_other(owners, was->path, old->info.name) &&
            rat_txn_add(txn, "rmdir %s", was->path) != 0)
        {
            return -1;
        }
    }
    return 0;
}

/** the list of operations of the install */
/** where a file of the new version goes */
typedef enum
{
    PUT_IN_PLACE, // at its path
    PUT_NEXT_TO,  // at <path>.ratnew: the person changed the settings file
    PUT_NOWHERE,  // the person changed the settings file, and the new one is the same as the old
} put_t;

/**
 * find where a file of the new version goes. a settings file does not
 * go in place when the old version has it and the person changed it, or
 * when no package owns it and it is there (a remove kept it).
 * @return 0, or -1 when <path>.ratnew is a folder.
 */
static int find_place(rat_t *rat, const rat_entry_t *entry, const old_t *old, unsigned flags,
                      put_t *put_out, rat_error_t *err)
{
    *put_out = PUT_IN_PLACE;
    if (!rat_is_settings(entry))
    {
        return 0;
    }
    const rat_entry_t *was = old_entry(old, entry->path);
    char *path = rat_path(rat, entry->path);
    struct stat st;
    bool kept = !was && !(flags & RAT_FORCE) && path && lstat(path, &st) == 0 &&
                S_ISREG(st.st_mode);
    bool changed = was && was->type == RAT_ENTRY_FILE &&
                   rat_disk_state(rat, was) == RAT_DISK_CHANGED;
    uint8_t sha[32];
    bool already_new = (kept || changed) && rat_sha256_file(path, sha, NULL) == 0 &&
                       memcmp(sha, entry->sha256, sizeof(sha)) == 0;
    free(path);
    if ((!kept && !changed) || already_new)
    {
        return 0; // also when the file on the disk is the new version already
    }
    if (changed && memcmp(was->sha256, entry->sha256, sizeof(sha)) == 0)
    {
        *put_out = PUT_NOWHERE;
        return 0;
    }

    char rel[RAT_PATH_MAX + sizeof(RAT_NEW_SUFFIX)];
    snprintf(rel, sizeof(rel), "%s" RAT_NEW_SUFFIX, entry->path);
    path = rat_path(rat, rel);
    bool folder = path && lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
    free(path);
    if (folder)
    {
        return rat_fail(err, "/%s is a folder: the new version of /%s goes there", rel,
                        entry->path);
    }
    *put_out = PUT_NEXT_TO;
    return 0;
}

static int make_list(rat_t *rat, const rat_package_t *package, const old_t *old,
                     unsigned flags, const rat_owners_t *owners, rat_txn_t *txn, rat_note_t note,
                     void *context, rat_error_t *err)
{
    if (remove_old(rat, package, old, owners, txn, note, context) != 0)
    {
        return rat_fail(err, "out of memory");
    }
    for (int i = 0; i < package->count; i++)
    {
        const rat_entry_t *entry = &package->entries[i];
        int added;
        if (entry->type == RAT_ENTRY_DIR)
        {
            // only a folder that is not there; an existing one keeps its mode.
            // a file of the old version in its place is removed before
            char *path = rat_path(rat, entry->path);
            struct stat st;
            bool there = path && lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
            free(path);
            added = there ? 0 : rat_txn_add(txn, "mkdir %04o %s", (unsigned)entry->mode,
                                            entry->path);
        }
        else
        {
            put_t put;
            if (find_place(rat, entry, old, flags, &put, err) != 0)
            {
                return -1;
            }
            char name[RAT_STAGE_NAME_MAX];
            rat_stage_name(entry->path, name);
            added = 0;
            if (put == PUT_IN_PLACE)
            {
                added = rat_txn_add(txn, "move %s %s", name, entry->path);
            }
            else if (put == PUT_NEXT_TO)
            {
                rat_say(note, context, "/%s stays as it is; the new version is /%s%s",
                        entry->path, entry->path, RAT_NEW_SUFFIX);
                added = rat_txn_add(txn, "move %s %s%s", name, entry->path, RAT_NEW_SUFFIX);
            }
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
    old_t old = {0};
    rat_owners_t owners = {0};
    rat_txn_t txn;
    rat_txn_init(&txn);
    int result = -1;
    if (rat_package_unpack(path, RAT_MACHINE_ARCH, stage, &package, err) != 0)
    {
        goto clean_stage;
    }
    if (check_installed(rat, &package.info, flags, &old, err) != 0 ||
        rat_owners_load(rat, &owners, err) != 0)
    {
        goto clean_package;
    }
    if (!(flags & RAT_NODEPS) &&
        (rat_check_depends(rat, &package.info, err) != 0 ||
         (old.installed && rat_check_dependents(rat, &package.info, err) != 0)))
    {
        goto clean_package;
    }
    for (int i = 0; i < package.count; i++)
    {
        bool replaced;
        if (check_entry(rat, &owners, &old, &package.entries[i], flags, &replaced, err) != 0)
        {
            goto clean_package;
        }
        if (replaced)
        {
            rat_say(note, context, "replaced /%s, which no package owned", package.entries[i].path);
        }
    }
    bool as_depend = (flags & RAT_DEPEND) && (!old.installed || old.info.as_depend);
    if (stage_record(rat, &package, as_depend, err) != 0 ||
        make_list(rat, &package, &old, flags, &owners, &txn, note, context, err) != 0)
    {
        goto clean_package;
    }

    char what[RAT_NAME_MAX + 2 * RAT_VERSION_MAX + 80];
    if (old.installed)
    {
        bool newer = rat_version_compare(package.info.version, package.info.release,
                                         old.info.version, old.info.release) > 0;
        snprintf(what, sizeof(what), "%s %s %s-%ld to %s-%ld", newer ? "upgrade" : "downgrade",
                 package.info.name, old.info.version, old.info.release, package.info.version,
                 package.info.release);
    }
    else
    {
        snprintf(what, sizeof(what), "install %s %s-%ld", package.info.name,
                 package.info.version, package.info.release);
    }
    result = rat_txn_commit(rat, &txn, what, err);
    rat_txn_free(&txn);
    old_free(&old);
    rat_owners_free(&owners);
    rat_package_free(&package);
    free(stage);
    return result;

clean_package:
    rat_txn_free(&txn);
    old_free(&old);
    rat_owners_free(&owners);
    rat_package_free(&package);
clean_stage:
    rat_remove_tree(stage);
    free(stage);
    return result;
}
