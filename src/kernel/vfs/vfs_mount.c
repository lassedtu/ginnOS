#include "vfs.h"

#include "common/string.h"
#include "kernel/sync/spinlock.h"

/**
 * @file vfs_mount.c
 * @brief VFS mount table.
 *
 * holds the set of mounted filesystems keyed by path prefix. path-based
 * operations resolve a path to the mount whose prefix is the longest match,
 * so "/" (the root) catches everything not claimed by a more specific mount
 * like "/dev" or "/proc". today only root is mounted, but the table makes
 * additional pseudo-filesystems a matter of calling vfs_mount().
 */

#define VFS_MOUNT_MAX 8

typedef struct
{
    char prefix[VFS_PATH_MAX]; // mount point, e.g. "/" or "/dev"
    fs_mount_t *mount;         // backing filesystem, or NULL if the slot is free
} vfs_mount_entry_t;

static vfs_mount_entry_t mount_table[VFS_MOUNT_MAX];

// guards mount_table. every path lookup reads it, so mounting must not race
// a resolve. a resolved fs_mount_t stays valid only until its umount; the
// kernel never unmounts while running, revisit when umount gets a caller.
static spinlock_t mount_lock;

/**
 * find the slot holding an exact prefix match, or NULL if none. caller
 * holds mount_lock.
 */
static vfs_mount_entry_t *find_exact(const char *prefix)
{
    for (int i = 0; i < VFS_MOUNT_MAX; i++)
    {
        if (mount_table[i].mount && strcmp(mount_table[i].prefix, prefix) == 0)
        {
            return &mount_table[i];
        }
    }
    return NULL;
}

/**
 * check whether prefix covers path: either prefix is "/" (covers everything)
 * or path equals prefix or begins with "prefix/".
 */
static bool prefix_covers(const char *prefix, const char *path)
{
    if (prefix[0] == '/' && prefix[1] == '\0')
    {
        return true; // root matches every absolute path
    }

    uint32_t plen = (uint32_t)strlen(prefix);
    if (strncmp(path, prefix, plen) != 0)
    {
        return false;
    }

    // the next character must end the component: either end of string or '/'.
    return path[plen] == '\0' || path[plen] == '/';
}

kerr_t vfs_mount(const char *prefix, fs_mount_t *mount)
{
    if (!prefix || !mount || !mount->is_mounted || prefix[0] != '/')
    {
        return KERR_INVAL;
    }

    if (strlen(prefix) >= VFS_PATH_MAX)
    {
        return KERR_INVAL;
    }

    uint32_t flags = spin_lock_irqsave(&mount_lock);

    // replacing an existing mount at the same prefix is allowed.
    vfs_mount_entry_t *slot = find_exact(prefix);
    if (!slot)
    {
        for (int i = 0; i < VFS_MOUNT_MAX; i++)
        {
            if (!mount_table[i].mount)
            {
                slot = &mount_table[i];
                break;
            }
        }
    }

    if (slot)
    {
        strncpy(slot->prefix, prefix, VFS_PATH_MAX - 1);
        slot->prefix[VFS_PATH_MAX - 1] = '\0';
        slot->mount = mount;
    }

    spin_unlock_irqrestore(&mount_lock, flags);
    return slot ? KERR_OK : KERR_NOSPC;
}

kerr_t vfs_umount(const char *prefix)
{
    if (!prefix)
    {
        return KERR_INVAL;
    }

    uint32_t flags = spin_lock_irqsave(&mount_lock);

    vfs_mount_entry_t *slot = find_exact(prefix);
    if (slot)
    {
        slot->mount = NULL;
        slot->prefix[0] = '\0';
    }

    spin_unlock_irqrestore(&mount_lock, flags);
    return slot ? KERR_OK : KERR_NOENT;
}

bool vfs_mount_at(uint32_t index, char *prefix_out, uint32_t prefix_size, fs_mount_t **mount_out)
{
    bool found = false;
    uint32_t flags = spin_lock_irqsave(&mount_lock);
    for (int i = 0; i < VFS_MOUNT_MAX; i++)
    {
        if (!mount_table[i].mount)
        {
            continue;
        }
        if (index-- == 0)
        {
            strncpy(prefix_out, mount_table[i].prefix, prefix_size - 1);
            prefix_out[prefix_size - 1] = '\0';
            *mount_out = mount_table[i].mount;
            found = true;
            break;
        }
    }
    spin_unlock_irqrestore(&mount_lock, flags);
    return found;
}

fs_mount_t *vfs_resolve_mount_path(const char *path, const char **rel_out)
{
    if (!path || path[0] != '/')
    {
        return NULL;
    }

    // resolve to the longest-matching mount, tracking its prefix length so we
    // can hand the backing fs a path relative to its own mount point rather
    // than the full absolute path.
    fs_mount_t *best = NULL;
    uint32_t best_len = 0;

    uint32_t flags = spin_lock_irqsave(&mount_lock);
    for (int i = 0; i < VFS_MOUNT_MAX; i++)
    {
        if (!mount_table[i].mount || !prefix_covers(mount_table[i].prefix, path))
        {
            continue;
        }

        uint32_t plen = (uint32_t)strlen(mount_table[i].prefix);
        if (best == NULL || plen > best_len)
        {
            best = mount_table[i].mount;
            best_len = plen;
        }
    }
    spin_unlock_irqrestore(&mount_lock, flags);

    if (!best)
    {
        return NULL;
    }

    if (rel_out)
    {
        // the root mount "/" owns the whole path: hand it through unchanged so
        // the backing fs still sees a leading '/'. for a sub-mount like "/dev",
        // strip the prefix so "/dev/fb0" becomes "/fb0" and "/dev" becomes "/".
        // the relative path always keeps a leading '/' so backends have a
        // consistent root-relative contract.
        if (best_len <= 1)
        {
            *rel_out = path; // root mount: full path, already leading '/'.
        }
        else
        {
            *rel_out = path + best_len; // points at the '/' after the prefix,
                                        // or at the trailing '\0' for an exact
                                        // mount-point match.
            if ((*rel_out)[0] == '\0')
            {
                *rel_out = "/"; // exact mount point resolves to the fs root.
            }
        }
    }

    return best;
}

kerr_t vfs_mount_root(fs_mount_t *mount)
{
    // the root mount is just the entry at "/".
    return vfs_mount("/", mount);
}

/**
 * run an operation on each mounted filesystem.
 * @return KERR_OK, or the error of the first one that failed.
 */
static kerr_t for_each_mount(kerr_t (*operation)(fs_mount_t *mount))
{
    // the sync of a disk can sleep, so it is not done under mount_lock. the
    // kernel never unmounts, so a mount from vfs_mount_at stays valid.
    kerr_t result = KERR_OK;
    char prefix[VFS_PATH_MAX];
    fs_mount_t *mount;
    for (uint32_t i = 0; vfs_mount_at(i, prefix, sizeof(prefix), &mount); i++)
    {
        kerr_t err = operation(mount);
        if (kerr_failed(err) && kerr_ok(result))
        {
            result = err;
        }
    }
    return result;
}

kerr_t vfs_sync_all(void)
{
    return for_each_mount(fs_sync_fs);
}

kerr_t vfs_shutdown_all(void)
{
    return for_each_mount(fs_shutdown);
}

kerr_t vfs_remount_rw(const char *prefix)
{
    char at[VFS_PATH_MAX];
    fs_mount_t *mount;
    for (uint32_t i = 0; vfs_mount_at(i, at, sizeof(at), &mount); i++)
    {
        if (strcmp(at, prefix) == 0)
        {
            return fs_remount_rw(mount);
        }
    }
    return KERR_INVAL;
}
