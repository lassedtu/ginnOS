#include "syscall_internal.h"

#include "kernel/errno.h"
#include "kernel/process/process.h"
#include "kernel/vfs/vfs.h"

#define MS_REMOUNT 32 // the value of <sys/mount.h>, as on Linux

/**
 * SYS_mount: allow the writes to a mounted filesystem (root only). the
 * arguments are those of Linux, but only a remount without other flags is
 * possible: the kernel mounts the root, /dev, /tmp and /proc itself.
 * args: source (not used), target, type (not used), flags, data (not used).
 * returns 0, -EPERM, -EINVAL (other flags, or nothing is mounted at the
 * target), -EIO, or the error of the path.
 */
syscall_ret_t sys_mount(struct registers *regs)
{
    if (process_current()->euid != 0)
    {
        return -EPERM;
    }
    if (syscall_arg(regs, 3) != MS_REMOUNT)
    {
        return -EINVAL;
    }

    char resolved[PATH_MAX];
    int32_t err = resolve_user_path_at(AT_FDCWD, (const char *)syscall_arg(regs, 1), resolved,
                                       sizeof(resolved), true);
    if (err < 0)
    {
        return err;
    }
    return kerr_to_errno(vfs_remount_rw(resolved));
}
