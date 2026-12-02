/**
 * @file remove.c
 * @brief librat: remove an installed package.
 *
 * the files and links of the package go, then its folders, the deepest
 * first, when they are empty and the base image and the other packages
 * do not use them. the record goes last, so an interrupted remove still
 * has a record until the transaction is done.
 */

#include "internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/** true if a package other than name, or the base image, owns path */
static bool used_by_other(const rat_owners_t *owners, const char *path, const char *name)
{
    int count;
    const rat_owned_t *owned = rat_owners_find(owners, path, &count);
    for (int i = 0; i < count; i++)
    {
        if (!owned[i].owner || strcmp(owned[i].owner, name) != 0)
        {
            return true;
        }
    }
    return false;
}

/**
 * look at a file or link on the disk before it is removed.
 * @return true if the remove operation must be added (the path is a file
 *         or a link); notes tell about a changed or replaced path.
 */
static bool check_on_disk(rat_t *rat, const rat_entry_t *entry, rat_note_t note, void *context)
{
    char *path = rat_path(rat, entry->path);
    if (!path)
    {
        return true; // the remove operation reports a failure, if there is one
    }
    struct stat st;
    bool remove = true;
    if (lstat(path, &st) != 0)
    {
        remove = false; // it is gone already
    }
    else if (S_ISDIR(st.st_mode))
    {
        rat_say(note, context, "/%s is now a folder, so it stays", entry->path);
        remove = false;
    }
    else if (entry->type == RAT_ENTRY_FILE)
    {
        uint8_t sha[32];
        if (!S_ISREG(st.st_mode) || rat_sha256_file(path, sha, NULL) != 0 ||
            memcmp(sha, entry->sha256, sizeof(sha)) != 0)
        {
            rat_say(note, context, "/%s was changed after the install; it is removed too",
                    entry->path);
        }
    }
    free(path);
    return remove;
}

int rat_remove(rat_t *rat, const char *name, rat_note_t note, void *context, rat_error_t *err)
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
    }
    // sorted by path, so from the end a folder comes after what is in it
    for (int i = count - 1; i >= 0; i--)
    {
        const rat_entry_t *entry = &entries[i];
        if (entry->type == RAT_ENTRY_DIR && !used_by_other(&owners, entry->path, name) &&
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
