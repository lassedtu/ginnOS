#pragma once

#include "common/error.h"
#include "kernel/fs/fs.h"

// maximum length of an absolute path (including the null terminator).
#define VFS_PATH_MAX 256

// whence values for vfs_lseek (ABI: SEEK_SET, SEEK_CUR, SEEK_END)
#define VFS_SEEK_SET 0
#define VFS_SEEK_CUR 1
#define VFS_SEEK_END 2

typedef fs_stat_t vfs_stat_t;

/**
 * virtual file system file handle structure representing an open file or directory.
 * this structure is used to abstract the underlying filesystem implementation.
 */
typedef struct
{
    fs_mount_t *mount;
    fs_file_t file;
} vfs_file_t;

/**
 * mount a filesystem as the root filesystem.
 * convenience wrapper for vfs_mount("/", mount).
 * @param mount pointer to the filesystem mount structure to be used as the root filesystem.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_mount_root(fs_mount_t *mount);

/**
 * mount a filesystem at a path prefix.
 * a later, more specific prefix takes precedence over a shorter one during
 * path resolution (e.g. "/dev" wins over "/"). remounting an existing prefix
 * replaces its backing filesystem.
 * @param prefix absolute mount point, e.g. "/" or "/dev".
 * @param mount the filesystem to mount there (must already be mounted).
 * @return KERR_OK on success, KERR_INVAL on bad input, KERR_NOSPC if full.
 */
kerr_t vfs_mount(const char *prefix, fs_mount_t *mount);

/**
 * a mounted filesystem, by its place in the mount table (for /proc/mounts).
 * @param index 0, 1, ... the entries in the order they were mounted.
 * @param prefix_out gets the mount point.
 * @param mount_out gets the filesystem.
 * @return false when index is past the last entry.
 */
bool vfs_mount_at(uint32_t index, char *prefix_out, uint32_t prefix_size, fs_mount_t **mount_out);

/**
 * unmount the filesystem at an exact path prefix.
 * @param prefix the mount point to remove.
 * @return KERR_OK on success, KERR_NOENT if nothing is mounted there.
 */
kerr_t vfs_umount(const char *prefix);

/**
 * find the mounted filesystem responsible for an absolute path, and the
 * sub-path relative to that mount's prefix.
 *
 * the backing filesystem is handed a path relative to its own mount point, not
 * the full absolute path: the root mount "/" sees the path unchanged (still
 * leading '/'), while a sub-mount at "/dev" sees "/fb0" for "/dev/fb0" and "/"
 * for "/dev" itself. the relative path always keeps a leading '/'.
 * @param path absolute path to resolve.
 * @param rel_out if non-NULL, receives a pointer into @p path (or a static "/")
 *                for the mount-relative sub-path. only valid while @p path is.
 * @return the backing mount, or NULL if no filesystem covers the path.
 */
fs_mount_t *vfs_resolve_mount_path(const char *path, const char **rel_out);

/**
 * replace the symbolic links along a canonical absolute path by their
 * targets (vfs_link.c).
 * @param path the real path, changed in place.
 * @param size the size of the path buffer.
 * @param follow_last also the last name, when it is a link.
 * @param root the process's root directory ("/" for the real one): an
 *        absolute target starts there, and ".." stops there.
 * @return KERR_OK (a missing name is left for the operation to report),
 *         KERR_LOOP (too many links), KERR_RANGE (the path got too long).
 */
kerr_t vfs_follow(char *path, uint32_t size, bool follow_last, const char *root);

/**
 * a real path as a process with this root directory sees it.
 * @return a pointer into path, or "/"; path itself when it is not under
 *         the root.
 */
const char *vfs_inside_root(const char *path, const char *root);

/**
 * the real path of a path as a process with this root sees it.
 * @return false when it does not fit in size.
 */
bool vfs_join_root(const char *root, const char *virtual_path, char *out, uint32_t size);

/**
 * read the target of the symbolic link at path, with a NUL.
 * @return KERR_OK, KERR_INVAL (not a link), KERR_RANGE, KERR_NOTFOUND.
 */
kerr_t vfs_readlink(const char *path, char *target, uint32_t size);

/** make a symbolic link at path to target. */
kerr_t vfs_symlink(const char *path, const char *target);

/**
 * give a file one more name (both paths on one mount, else KERR_INVAL).
 * @return KERR_OK, KERR_ISDIR, KERR_EXIST, KERR_RANGE, KERR_NOTFOUND.
 */
kerr_t vfs_link(const char *old_path, const char *new_path);

/**
 * make a named pipe or a device node (fs_ops_t mknod).
 */
kerr_t vfs_mknod(const char *path, uint32_t mode, uint32_t rdev);

/**
 * open a file or directory by absolute path in the virtual file system.
 * @param path absolute path to the file or directory.
 * @param file pointer to a vfs_file_t structure that will be initialized with the opened file
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_open(
    const char *path,
    vfs_file_t *file);

/**
 * create a regular file by absolute path.
 * @param path absolute path to the new file.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_create(const char *path);

/**
 * create a directory by absolute path.
 * @param path absolute path to the new directory.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_mkdir(const char *path);

/**
 * remove a file by absolute path.
 * @param path absolute path to the file to remove.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_remove(const char *path);

/**
 * remove a directory by absolute path.
 * @param path absolute path to the directory to remove.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_rmdir(const char *path);

/**
 * rename a file or directory by absolute paths.
 * @param old_path absolute path to the existing file or directory.
 * @param new_path absolute path to the new name for the file or directory.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_rename(const char *old_path, const char *new_path);

/**
 * stat a file or directory by absolute path.
 * @param path absolute path to the file or directory.
 * @param stat_out pointer to a vfs_stat_t structure that will be filled with the file's metadata.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_stat(const char *path, vfs_stat_t *stat_out);

/**
 * resolve an input path against the current working directory.
 * absolute paths are returned as-is, relative paths are prefixed with cwd.
 * @param cwd current working directory.
 * @param input user-provided path.
 * @param output destination buffer for resolved absolute path.
 * @param size size of destination buffer in bytes.
 * @return true on success, false if inputs are invalid or output would overflow.
 */
bool vfs_resolve_path(
    const char *cwd,
    const char *input,
    char *output,
    size_t size);

/**
 * join two path components into an output buffer.
 * avoids duplicate separators when base already ends with '/'.
 * @param base base path component.
 * @param name child path component.
 * @param out destination buffer.
 * @param size destination buffer size in bytes.
 * @return true on success, false on invalid input or insufficient output size.
 */
bool vfs_join_path(
    const char *base,
    const char *name,
    char *out,
    size_t size);

/**
 * read data from an open file in the virtual file system.
 * @param file pointer to the vfs_file_t structure representing the open file.
 * @param size number of bytes to read.
 * @param buffer pointer to the buffer where the read data will be stored.
 * @return number of bytes actually read, or 0 on failure.
 */
uint32_t vfs_read(
    vfs_file_t *file,
    uint32_t size,
    void *buffer);

/**
 * write data to an open file in the virtual file system.
 * @param file pointer to the vfs_file_t structure representing the open file.
 * @param size number of bytes to write.
 * @param buffer pointer to the source data.
 * @return number of bytes actually written, or 0 on failure.
 */
uint32_t vfs_write(
    vfs_file_t *file,
    uint32_t size,
    const void *buffer);

/**
 * cut or grow an open file to length bytes (growth reads as zeros).
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_truncate(vfs_file_t *file, uint64_t length);

/**
 * put the data of an open file on the media (fsync(2)).
 * @return KERR_OK, or an error code on failure.
 */
kerr_t vfs_fsync(vfs_file_t *file);

/**
 * put the data of every mounted filesystem on the media (sync(2)).
 * @return KERR_OK, or the error of the first filesystem that failed (the
 *         others are synced all the same).
 */
kerr_t vfs_sync_all(void);

/**
 * end the writes to every mounted filesystem before a reboot or a power
 * off: each is marked clean, refuses writes from now on, and has its data
 * on the media.
 * @return KERR_OK, or the error of the first filesystem that failed (the
 *         others are shut down all the same).
 */
kerr_t vfs_shutdown_all(void);

/**
 * allow the writes to the filesystem at a mount point.
 * @param prefix the mount point, as an absolute path without a final "/".
 * @return KERR_OK, KERR_INVAL if nothing is mounted there, or the error of
 *         the filesystem, which then stays read-only.
 */
kerr_t vfs_remount_rw(const char *prefix);

/**
 * read a directory entry from an open directory in the virtual file system.
 * @param file pointer to the vfs_file_t structure representing the open directory.
 * @param entryOut pointer to output directory entry.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t vfs_read_entry(
    vfs_file_t *file,
    fs_dirent_t *entryOut);

/**
 * close an open file in the virtual file system.
 * @param file pointer to the vfs_file_t structure representing the open file.
 * @return void
 */
void vfs_close(
    vfs_file_t *file);

/**
 * get the type of an open file in the virtual file system.
 * @param file pointer to the vfs_file_t structure representing the open file.
 * @return file type (FS_TYPE_FILE, FS_TYPE_DIR, or FS_TYPE_UNKNOWN).
 */
uint8_t vfs_file_type(
    vfs_file_t *file);

/**
 * issue a device-control (ioctl) request on an open file.
 * dispatches through the backing filesystem; only special filesystems (devfs)
 * implement it, forwarding to the device. others return -ENOTTY.
 * @param file pointer to the vfs_file_t representing the open file.
 * @param request driver-defined request code.
 * @param arg request-specific argument (typically a bounds-checked pointer).
 * @return 0 on success, or a negative errno on failure.
 */
int32_t vfs_ioctl(vfs_file_t *file, uint32_t request, void *arg);

/**
 * map an open file's memory into a process address space.
 * dispatches through the backing filesystem; only device nodes (devfs) that
 * forward to a mappable device succeed. others return -ENODEV.
 * @param file pointer to the vfs_file_t representing the open file.
 * @param page_directory physical address of the target process page directory.
 * @param virt page-aligned destination virtual address.
 * @param length bytes to map (page-multiple).
 * @param prot PROT_* bits.
 * @param offset page-aligned byte offset into the mapped object.
 * @return 0 on success, or a negative errno on failure.
 */
int32_t vfs_mmap(vfs_file_t *file, addr_space_t as, uintptr_t virt,
                 size_t length, int prot, uint64_t offset);

/**
 * move an open file's offset, as lseek does: through the filesystem's own
 * seek op if it has one (devfs), else the ext2 file cursor.
 * @param file the open file.
 * @param offset bytes relative to whence.
 * @param whence VFS_SEEK_SET, VFS_SEEK_CUR or VFS_SEEK_END.
 * @return the new offset, or a negative errno (EINVAL for a bad whence or a
 *         negative result).
 */
int64_t vfs_lseek(vfs_file_t *file, int64_t offset, int whence);

/**
 * move an open file's offset to its end (O_APPEND writes).
 * @param file the open file.
 */
void vfs_seek_end(vfs_file_t *file);

/**
 * stat an open file or directory.
 * @param file the open file.
 * @param stat_out receives its metadata.
 * @return KERR_OK, or an error code.
 */
kerr_t vfs_fstat(vfs_file_t *file, vfs_stat_t *stat_out);

/**
 * change the permission bits and/or owner of a file by path, or of an
 * open file.
 * @return KERR_OK, KERR_PERM if the filesystem keeps no owners, or the
 *         error of opening the path.
 */
kerr_t vfs_setattr(const char *path, const fs_attr_t *attr);
kerr_t vfs_fsetattr(vfs_file_t *file, const fs_attr_t *attr);
