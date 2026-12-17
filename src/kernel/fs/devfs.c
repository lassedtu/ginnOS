#include "devfs.h"
#include "kernel/errno.h"

#include "common/string.h"
#include "kernel/device/device.h"
#include "kernel/vfs/stat.h"
#include "common/memory.h"
#include "kernel/tty/pty.h"

/**
 * @file devfs.c
 * @brief read-only pseudo-filesystem backing the device registry.
 *
 * implements the fs_ops_t vtable so the generic fs_* layer can dispatch to it
 * exactly like ext2. paths arriving here are already mount-relative (the VFS
 * strips the "/dev" prefix, see vfs_resolve_mount_path): the directory root is
 * "/", and a device node is "/name" (e.g. "/fb0").
 *
 * state lives in the generic fs_file fields added for non-ext2 filesystems:
 *   - fs_data: the target device_t* for an open node (NULL for the root dir)
 *   - fs_pos:  the next registry index to yield from read_entry (root dir)
 */

/**
 * strip the single leading '/' from a mount-relative devfs path, giving the
 * bare device name. "/fb0" -> "fb0"; "/" -> "" (the directory root).
 */
// the /dev/pts directory. its entries are the pseudo-terminal pairs that
// exist (kernel/tty/pty.h); they are not in the device registry. this
// device has no ops, so the device hooks below do nothing on it
static device_t pts_dir = {.name = "pts"};

#define PTS_PREFIX "pts/"
#define PTS_PREFIX_LENGTH 4

/**
 * the device for a name under /dev: a registered device, the pts
 * directory, or the slave side of a pseudo-terminal (pts/N).
 * @return the device, or NULL.
 */
static device_t *devfs_lookup(const char *name)
{
    if (strcmp(name, "pts") == 0 || strcmp(name, "pts/") == 0)
    {
        return &pts_dir;
    }
    if (strncmp(name, PTS_PREFIX, PTS_PREFIX_LENGTH) == 0)
    {
        const char *digits = name + PTS_PREFIX_LENGTH;
        uint32_t index = 0;
        if (*digits == '\0' || (digits[0] == '0' && digits[1] != '\0'))
        {
            return NULL;
        }
        for (; *digits; digits++)
        {
            if (*digits < '0' || *digits > '9' || index >= PTY_MAX)
            {
                return NULL;
            }
            index = index * 10 + (uint32_t)(*digits - '0');
        }
        return pty_slave_device(index);
    }
    return device_find(name);
}

static const char *devfs_leaf(const char *path)
{
    if (path[0] == '/')
    {
        return path + 1;
    }
    return path;
}

static kerr_t devfs_open(fs_mount_t *mount, const char *path, fs_file_t *file)
{
    (void)mount;

    const char *name = devfs_leaf(path);

    // empty leaf means the "/dev" directory itself.
    if (name[0] == '\0')
    {
        file->fs_data = NULL;
        file->fs_pos = 0;
        file->file_type = FS_TYPE_DIR;
        return KERR_OK;
    }

    device_t *dev = devfs_lookup(name);
    if (!dev)
    {
        return KERR_NOENT;
    }
    if (dev == &pts_dir)
    {
        file->fs_data = dev;
        file->fs_pos = 0;
        file->file_type = FS_TYPE_DIR;
        return KERR_OK;
    }

    // a device node is a leaf "file"; the concrete device is remembered so a
    // later read/write/ioctl can route to it (per device family).
    file->fs_data = dev;
    file->fs_pos = 0;
    file->file_type = FS_TYPE_FILE;
    return KERR_OK;
}

/**
 * the stat of the devfs root (dev == NULL) or of a device node. devfs has
 * no inodes, sizes or times.
 */
static void devfs_fill_stat(const device_t *dev, fs_stat_t *stat_out)
{
    memset(stat_out, 0, sizeof(*stat_out));
    stat_out->links_count = 1;
    if (!dev || dev == &pts_dir)
    {
        stat_out->file_type = FS_TYPE_DIR;
        stat_out->mode = S_IFDIR | 0755;
        return;
    }
    stat_out->file_type = FS_TYPE_FILE;
    // a disk holds the files of every user: only root may use it directly
    stat_out->mode = dev->type == DEVICE_TYPE_BLOCK ? S_IFBLK | 0600 : S_IFCHR | 0666;
    stat_out->rdev = dev->number;
}

static kerr_t devfs_stat(fs_mount_t *mount, const char *path, fs_stat_t *stat_out)
{
    (void)mount;
    const char *name = devfs_leaf(path);

    device_t *dev = NULL;
    if (name[0] != '\0')
    {
        dev = devfs_lookup(name);
        if (!dev)
        {
            return KERR_NOENT;
        }
    }

    devfs_fill_stat(dev, stat_out);
    return KERR_OK;
}

static kerr_t devfs_fstat(fs_file_t *file, fs_stat_t *stat_out)
{
    devfs_fill_stat((const device_t *)file->fs_data, stat_out);
    return KERR_OK;
}

static kerr_t devfs_read_entry(fs_file_t *file, fs_dirent_t *entry_out)
{
    // only the directory root enumerates; a device node has no children.
    if (file->file_type != FS_TYPE_DIR)
    {
        return KERR_INVAL;
    }

    device_t *dev;
    uint8_t type = FS_TYPE_FILE;
    if (file->fs_data == &pts_dir)
    {
        // the pairs that exist; fs_pos is the next number to look at
        uint32_t index = (uint32_t)file->fs_pos; // in a directory, an entry number
        if (!pty_next(&index))
        {
            return KERR_NOENT;
        }
        dev = pty_slave_device(index);
        if (!dev)
        {
            return KERR_NOENT; // it went away just now
        }
        file->fs_pos = index + 1;
    }
    else
    {
        // the registered devices, then the pts directory
        dev = device_get((uint32_t)file->fs_pos);
        if (!dev && file->fs_pos == device_count())
        {
            dev = &pts_dir;
            type = FS_TYPE_DIR;
        }
        if (!dev)
        {
            return KERR_NOENT; // past the last entry: end of directory.
        }
        file->fs_pos++;
    }

    entry_out->inode = (uint32_t)file->fs_pos; // synthetic, 1-based; devfs has no inodes.
    entry_out->file_type = type;
    entry_out->size = 0;
    strncpy(entry_out->name, dev->name, sizeof(entry_out->name) - 1);
    entry_out->name[sizeof(entry_out->name) - 1] = '\0';
    return KERR_OK;
}

// devfs is read-only for filesystem structure, but a device node can carry
// byte i/o: read/write forward to the backing device at the file's cursor
// (fs_pos), which advances by the transferred count. mutations to the devfs
// namespace itself (create/mkdir/...) stay forbidden.

static uint32_t devfs_read(fs_file_t *file, uint32_t byte_count, void *data_out)
{
    device_t *dev = (device_t *)file->fs_data;
    if (!dev || !dev->ops || !dev->ops->read)
    {
        return 0;
    }

    uint32_t n = dev->ops->read(dev, file->fs_pos, data_out, byte_count);
    file->fs_pos += n;
    return n;
}

static uint32_t devfs_write(fs_file_t *file, uint32_t byte_count, const void *data_in)
{
    device_t *dev = (device_t *)file->fs_data;
    if (!dev || !dev->ops || !dev->ops->write)
    {
        return 0;
    }

    uint32_t n = dev->ops->write(dev, file->fs_pos, data_in, byte_count);
    file->fs_pos += n;
    return n;
}

static kerr_t devfs_fsync(fs_file_t *file)
{
    device_t *dev = (device_t *)file->fs_data;
    if (!dev || !dev->ops || !dev->ops->fsync)
    {
        return KERR_OK;
    }
    return dev->ops->fsync(dev);
}

/**
 * a device has no length to cut: like POSIX O_TRUNC on a device, this does
 * nothing, so "> /dev/null" works.
 */
static kerr_t devfs_truncate(fs_file_t *file, uint64_t length)
{
    (void)file;
    (void)length;
    return KERR_OK;
}

static kerr_t devfs_create(fs_mount_t *mount, const char *path)
{
    (void)mount;
    (void)path;
    return KERR_PERM;
}

static kerr_t devfs_mkdir(fs_mount_t *mount, const char *path)
{
    (void)mount;
    (void)path;
    return KERR_PERM;
}

static kerr_t devfs_remove(fs_mount_t *mount, const char *path)
{
    (void)mount;
    (void)path;
    return KERR_PERM;
}

static kerr_t devfs_rmdir(fs_mount_t *mount, const char *path)
{
    (void)mount;
    (void)path;
    return KERR_PERM;
}

static kerr_t devfs_rename(fs_mount_t *mount, const char *old_path, const char *new_path)
{
    (void)mount;
    (void)old_path;
    (void)new_path;
    return KERR_PERM;
}

static void devfs_close(fs_file_t *file)
{
    file->fs_data = NULL;
}

static int32_t devfs_ioctl(fs_file_t *file, uint32_t request, void *arg)
{
    // forward to the backing device's ioctl hook. fs_data holds the device_t*
    // stashed at open time; the directory root (fs_data == NULL) has none.
    device_t *dev = (device_t *)file->fs_data;
    if (!dev || !dev->ops || !dev->ops->ioctl)
    {
        return -ENOTTY; // device supports no ioctls
    }

    return dev->ops->ioctl(dev, request, arg);
}

static int32_t devfs_mmap(fs_file_t *file, addr_space_t as, uintptr_t virt,
                          size_t length, int prot, uint64_t offset)
{
    // forward to the backing device's mmap hook (e.g. the framebuffer maps its
    // LFB). a device without one is not mappable.
    device_t *dev = (device_t *)file->fs_data;
    if (!dev || !dev->ops || !dev->ops->mmap)
    {
        return -ENODEV; // device is not mappable
    }

    return dev->ops->mmap(dev, as, virt, length, prot, offset);
}

static int64_t devfs_seek(fs_file_t *file, int64_t offset, int whence)
{
    device_t *dev = (device_t *)file->fs_data;
    uint64_t size = (dev && dev->ops && dev->ops->size) ? dev->ops->size(dev) : 0;

    int64_t position = fs_seek_position(file->fs_pos, size, offset, whence);
    if (position >= 0)
    {
        file->fs_pos = (uint64_t)position;
    }
    return position;
}

// the devfs operations table handed to the generic fs layer.
static const fs_ops_t devfs_ops = {
    .open = devfs_open,
    .create = devfs_create,
    .mkdir = devfs_mkdir,
    .remove = devfs_remove,
    .rmdir = devfs_rmdir,
    .rename = devfs_rename,
    .stat = devfs_stat,
    .fstat = devfs_fstat,
    .read = devfs_read,
    .write = devfs_write,
    .truncate = devfs_truncate,
    .fsync = devfs_fsync,
    .read_entry = devfs_read_entry,
    .close = devfs_close,
    .ioctl = devfs_ioctl,
    .mmap = devfs_mmap,
    .seek = devfs_seek,
};

kerr_t devfs_mount(fs_mount_t *mount)
{
    if (!mount)
    {
        return KERR_INVAL;
    }

    mount->ops = &devfs_ops;
    mount->type = "devfs";
    mount->source = "devfs";
    mount->fs_data = NULL; // devfs reads the live registry; no per-mount state.
    mount->read_only = 0;
    mount->is_mounted = 1;
    return KERR_OK;
}

struct device *devfs_device(const fs_file_t *file)
{
    if (!file || file->ops != &devfs_ops || file->file_type != FS_TYPE_FILE)
    {
        return NULL;
    }
    return file->fs_data;
}
