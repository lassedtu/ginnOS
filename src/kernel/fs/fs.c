#include "fs.h"
#include "kernel/errno.h"
#include "ext2_ops.h"

/**
 * @file fs.c
 * @brief generic filesystem layer.
 *
 * fs_* dispatches through the mounted filesystem's operations vtable
 * (fs_ops_t) and never names a concrete filesystem. fs_mount() is the one
 * place that picks a filesystem implementation; today that is always ext2,
 * but adding another means providing its own fs_ops_t and selecting it here.
 */

bool fs_mount(fs_mount_t *mount, block_device_t *device)
{
    if (!mount || !device)
    {
        return false;
    }

    // ext2 is the only filesystem for now; this is where a future mount would
    // probe the device and choose between ext2/FAT32/etc.
    if (kerr_failed(ext2_ops_mount(mount, device)))
    {
        return false;
    }

    mount->is_mounted = 1;
    return true;
}

kerr_t fs_open(fs_mount_t *mount, const char *path, fs_file_t *file)
{
    kerr_t err;

    if (!mount || !file || !path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }

    err = mount->ops->open(mount, path, file);
    if (kerr_failed(err))
    {
        return err;
    }

    // remember which filesystem this file lives on so file-level calls
    // dispatch without needing the mount again.
    file->ops = mount->ops;
    file->is_open = 1;
    return KERR_OK;
}

kerr_t fs_create(fs_mount_t *mount, const char *path)
{
    if (!mount || !path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }

    return mount->ops->create(mount, path);
}

kerr_t fs_mkdir(fs_mount_t *mount, const char *path)
{
    if (!mount || !path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }

    return mount->ops->mkdir(mount, path);
}

kerr_t fs_remove(fs_mount_t *mount, const char *path)
{
    if (!mount || !path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }

    return mount->ops->remove(mount, path);
}

kerr_t fs_rmdir(fs_mount_t *mount, const char *path)
{
    if (!mount || !path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }

    return mount->ops->rmdir(mount, path);
}

kerr_t fs_rename(fs_mount_t *mount, const char *old_path, const char *new_path)
{
    if (!mount || !old_path || !new_path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }

    return mount->ops->rename(mount, old_path, new_path);
}

kerr_t fs_find_link(fs_mount_t *mount, const char *path, bool follow_last, char *target,
                    uint32_t size, uint32_t *end_out)
{
    *end_out = 0;
    if (!mount || !path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }
    if (!mount->ops->find_link)
    {
        return KERR_OK;
    }
    return mount->ops->find_link(mount, path, follow_last, target, size, end_out);
}

kerr_t fs_readlink(fs_mount_t *mount, const char *path, char *target, uint32_t size)
{
    if (!mount || !path || !mount->is_mounted || !mount->ops->readlink)
    {
        return KERR_INVAL;
    }
    return mount->ops->readlink(mount, path, target, size);
}

kerr_t fs_symlink(fs_mount_t *mount, const char *path, const char *target)
{
    if (!mount || !path || !target || !mount->is_mounted)
    {
        return KERR_INVAL;
    }
    if (!mount->ops->symlink)
    {
        return KERR_PERM;
    }
    return mount->ops->symlink(mount, path, target);
}

kerr_t fs_link(fs_mount_t *mount, const char *old_path, const char *new_path)
{
    if (!mount || !old_path || !new_path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }
    if (!mount->ops->link)
    {
        return KERR_PERM;
    }
    return mount->ops->link(mount, old_path, new_path);
}

kerr_t fs_mknod(fs_mount_t *mount, const char *path, uint32_t mode, uint32_t rdev)
{
    if (!mount || !path || !mount->is_mounted)
    {
        return KERR_INVAL;
    }
    if (!mount->ops->mknod)
    {
        return KERR_PERM;
    }
    return mount->ops->mknod(mount, path, mode, rdev);
}

kerr_t fs_stat(fs_mount_t *mount, const char *path, fs_stat_t *stat_out)
{
    if (!mount || !path || !stat_out || !mount->is_mounted)
    {
        return KERR_INVAL;
    }

    return mount->ops->stat(mount, path, stat_out);
}

uint32_t fs_read(fs_file_t *file, uint32_t byteCount, void *dataOut)
{
    if (!file || !file->is_open)
    {
        return 0;
    }

    return file->ops->read(file, byteCount, dataOut);
}

uint32_t fs_write(fs_file_t *file, uint32_t byteCount, const void *dataIn)
{
    if (!file || !file->is_open)
    {
        return 0;
    }

    return file->ops->write(file, byteCount, dataIn);
}

kerr_t fs_truncate(fs_file_t *file, uint64_t length)
{
    if (!file || !file->is_open)
    {
        return KERR_INVAL;
    }

    return file->ops->truncate(file, length);
}

kerr_t fs_fsync(fs_file_t *file)
{
    if (!file || !file->is_open)
    {
        return KERR_INVAL;
    }

    return file->ops->fsync ? file->ops->fsync(file) : KERR_OK;
}

kerr_t fs_shutdown(fs_mount_t *mount)
{
    if (mount && mount->ops && mount->ops->shutdown)
    {
        return mount->ops->shutdown(mount);
    }
    return fs_sync_fs(mount);
}

kerr_t fs_remount_rw(fs_mount_t *mount)
{
    if (!mount || !mount->ops)
    {
        return KERR_INVAL;
    }
    return mount->ops->remount_rw ? mount->ops->remount_rw(mount) : KERR_OK;
}

bool fs_is_read_only(const fs_mount_t *mount)
{
    return mount->ops->is_read_only && mount->ops->is_read_only(mount);
}

kerr_t fs_sync_fs(fs_mount_t *mount)
{
    if (!mount || !mount->ops || !mount->ops->sync_fs)
    {
        return KERR_OK;
    }

    return mount->ops->sync_fs(mount);
}

kerr_t fs_read_entry(fs_file_t *file, fs_dirent_t *entryOut)
{
    if (!file || !entryOut || !file->is_open)
    {
        return KERR_INVAL;
    }

    return file->ops->read_entry(file, entryOut);
}

void fs_close(fs_file_t *file)
{
    if (!file || !file->is_open)
    {
        return;
    }

    file->ops->close(file);
    file->is_open = 0;
    file->file_type = FS_TYPE_UNKNOWN;
}

uint8_t fs_file_type(const fs_file_t *file)
{
    if (!file)
    {
        return FS_TYPE_UNKNOWN;
    }

    return file->file_type;
}

int32_t fs_ioctl(fs_file_t *file, uint32_t request, void *arg)
{
    if (!file || !file->is_open)
    {
        return -EBADF;
    }

    // a filesystem without an ioctl op supports no device control: -ENOTTY,
    // the same "inappropriate ioctl for device" errno a regular file returns.
    if (!file->ops->ioctl)
    {
        return -ENOTTY;
    }

    return file->ops->ioctl(file, request, arg);
}

int32_t fs_mmap(fs_file_t *file, addr_space_t as, uintptr_t virt,
                size_t length, int prot, uint64_t offset)
{
    if (!file || !file->is_open)
    {
        return -EBADF;
    }

    // a filesystem without an mmap op has nothing mappable: -ENODEV.
    if (!file->ops->mmap)
    {
        return -ENODEV;
    }

    return file->ops->mmap(file, as, virt, length, prot, offset);
}

int64_t fs_seek(fs_file_t *file, int64_t offset, int whence)
{
    if (!file || !file->is_open)
    {
        return -EBADF;
    }

    // no seek op: tell the caller to handle it (ext2 uses its own cursor).
    if (!file->ops->seek)
    {
        return -ENOSYS;
    }

    return file->ops->seek(file, offset, whence);
}

int64_t fs_seek_position(uint64_t current, uint64_t size, int64_t offset, int whence)
{
    uint64_t base;
    switch (whence)
    {
    case 0:
        base = 0;
        break;
    case 1:
        base = current;
        break;
    case 2:
        base = size;
        break;
    default:
        return -EINVAL;
    }
    if (base > (uint64_t)INT64_MAX)
    {
        return -EOVERFLOW;
    }
    int64_t start = (int64_t)base;
    if (offset > 0 && start > INT64_MAX - offset)
    {
        return -EOVERFLOW;
    }
    int64_t position = start + offset;
    return position < 0 ? -EINVAL : position;
}

kerr_t fs_fstat(fs_file_t *file, fs_stat_t *stat_out)
{
    if (!file || !file->is_open || !file->ops->fstat)
    {
        return KERR_INVAL;
    }
    return file->ops->fstat(file, stat_out);
}

kerr_t fs_setattr(fs_file_t *file, const fs_attr_t *attr)
{
    if (!file || !file->is_open)
    {
        return KERR_INVAL;
    }
    if (!file->ops->setattr)
    {
        return KERR_PERM;
    }
    return file->ops->setattr(file, attr);
}
