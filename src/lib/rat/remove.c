/**
 * @file remove.c
 * @brief librat: remove an installed package.
 *
 * the files and links of the package go, then its folders, the deepest
 * first, when they are empty and the base image and the other packages
 * do not use them. the record goes last, so an interrupted remove still
 * has a record until the transaction is done. a settings file (under
 * etc/) that the person changed stays, but the <path>.ratnew of a
 * settings file goes: nothing uses it after the remove.
 */

#include "internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

rat_disk_t rat_disk_state(const rat_t *rat, const rat_entry_t *entry)
{
    char *path = rat_path(rat, entry->path);
    if (!path)
    {
        return RAT_DISK_CHANGED;
    }
    struct stat st;
    rat_disk_t state = RAT_DISK_CHANGED;
    if (lstat(path, &st) != 0)
    {
        state = RAT_DISK_GONE;
    }
    else if (S_ISDIR(st.st_mode))
    {
        state = RAT_DISK_FOLDER;
    }
    else if (entry->type == RAT_ENTRY_LINK && S_ISLNK(st.st_mode))
    {
        char target[RAT_PATH_MAX + 1];
        ssize_t n = readlink(path, target, sizeof(target) - 1);
        target[n > 0 ? n : 0] = '\0';
        state = n > 0 && strcmp(target, entry->target) == 0 ? RAT_DISK_SAME : RAT_DISK_CHANGED;
    }
    else if (entry->type == RAT_ENTRY_FILE && S_ISREG(st.st_mode))
    {
        uint8_t sha[32];
        state = rat_sha256_file(path, sha, NULL) == 0 && memcmp(sha, entry->sha256, 32) == 0
                    ? RAT_DISK_SAME
                    : RAT_DISK_CHANGED;
    }
    free(path);
    return state;
}

/**
 * look at a file or link on the disk before it is removed.
 * @return true if the remove operation must be added (the path is a file
 *         or a link); notes tell about a changed or replaced path.
 */
static bool check_on_disk(rat_t *rat, const rat_entry_t *entry, rat_note_t note, void *context)
{
    switch (rat_disk_state(rat, entry))
    {
    case RAT_DISK_GONE:
        return false;
    case RAT_DISK_FOLDER:
        rat_say(note, context, "/%s is now a folder, so it stays", entry->path);
        return false;
    case RAT_DISK_CHANGED:
        if (rat_is_settings(entry))
        {
            rat_say(note, context, "/%s was changed, so it stays", entry->path);
            return false;
        }
        rat_say(note, context, "/%s was changed after the install; it is removed too",
                entry->path);
        return true;
    case RAT_DISK_SAME:
        break;
    }
    return true;
}

/** true if <path>.ratnew of a settings file is there and is not a folder */
static bool has_ratnew(const rat_t *rat, const rat_entry_t *entry)
{
    char rel[RAT_PATH_MAX + sizeof(RAT_NEW_SUFFIX)];
    snprintf(rel, sizeof(rel), "%s" RAT_NEW_SUFFIX, entry->path);
    char *path = rat_path(rat, rel);
    struct stat st;
    bool there = path && lstat(path, &st) == 0 && !S_ISDIR(st.st_mode);
    free(path);
    return there;
}

int rat_remove(rat_t *rat, const char *name, unsigned flags, rat_note_t note, void *context,
               rat_error_t *err)
{
    if (!rat->writable)
    {
        return rat_fail(err, "the root is open for queries only");
    }
    rat_info_t info;
    if (rat_info(rat, name, &info, err) != 0)
    {
        return -1;
    }
    if (!(flags & RAT_NODEPS) && rat_check_needed(rat, name, err) != 0)
    {
        rat_info_free(&info);
        return -1;
    }
    rat_entry_t *entries = NULL;
    int count = 0;
    rat_owners_t owners = {0};
    rat_txn_t txn;
    rat_txn_init(&txn);
    int result = -1;
    if (rat_files(rat, name, &entries, &count, err) != 0 ||
        rat_owners_load(rat, &owners, err) != 0)
    {
        goto done;
    }

    for (int i = 0; i < count; i++)
    {
        const rat_entry_t *entry = &entries[i];
        if (entry->type != RAT_ENTRY_DIR && check_on_disk(rat, entry, note, context) &&
            rat_txn_add(&txn, "remove %s", entry->path) != 0)
        {
            rat_fail(err, "out of memory");
            goto done;
        }
        if (rat_is_settings(entry) && has_ratnew(rat, entry) &&
            rat_txn_add(&txn, "remove %s%s", entry->path, RAT_NEW_SUFFIX) != 0)
        {
            rat_fail(err, "out of memory");
            goto done;
        }
    }
    // sorted by path, so from the end a folder comes after what is in it
    for (int i = count - 1; i >= 0; i--)
    {
        const rat_entry_t *entry = &entries[i];
        if (entry->type == RAT_ENTRY_DIR && !rat_owned_by_other(&owners, entry->path, name) &&
            rat_txn_add(&txn, "rmdir %s", entry->path) != 0)
        {
            rat_fail(err, "out of memory");
            goto done;
        }
    }
    if (rat_txn_add(&txn, "unrecord %s", name) != 0)
    {
        rat_fail(err, "out of memory");
        goto done;
    }

    char what[RAT_NAME_MAX + RAT_VERSION_MAX + 40];
    snprintf(what, sizeof(what), "remove %s %s-%ld", info.name, info.version, info.release);
    result = rat_txn_commit(rat, &txn, what, err);

done:
    rat_txn_free(&txn);
    rat_owners_free(&owners);
    rat_entries_free(entries, count);
    rat_info_free(&info);
    return result;
}
