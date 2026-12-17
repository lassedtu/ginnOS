/**
 * fsck.ext2: check and repair an ext2 file system.
 *
 *   fsck.ext2 [-f] [-n | -p | -y] DEVICE
 *
 * a file system that was unmounted cleanly is not checked, unless -f is
 * given or it reached its maximum mount count. without -p and -y it
 * changes nothing. it does not ask questions, as e2fsck does.
 */

#include "fsck.h"

#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int usage(void)
{
    fputs("usage: fsck.ext2 [-f] [-n | -p | -y] DEVICE\n"
          "  -f  check a file system that is marked clean too\n"
          "  -n  change nothing (the default)\n"
          "  -p  repair what loses no data, and stop at other problems\n"
          "  -y  repair all problems\n",
          stderr);
    return FSCK_BAD_USAGE;
}

typedef enum
{
    MOUNTED_NO, // or read-only
    MOUNTED_RW,
    MOUNTED_UNKNOWN,
} mounted_t;

/**
 * find if a device is mounted for writes. /proc/mounts has its name without
 * /dev/ in the first field, and "ro" or "rw" in the fourth.
 */
static mounted_t find_mount(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISBLK(st.st_mode))
    {
        return MOUNTED_NO; // an image file
    }
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    FILE *mounts = fopen("/proc/mounts", "r");
    if (!mounts)
    {
        return MOUNTED_UNKNOWN;
    }
    mounted_t result = MOUNTED_NO;
    char line[512];
    while (fgets(line, sizeof(line), mounts))
    {
        char source[64];
        char mode[16];
        if (sscanf(line, "%63s %*s %*s %15s", source, mode) == 2 && strcmp(source, name) == 0 &&
            strncmp(mode, "rw", 2) == 0)
        {
            result = MOUNTED_RW;
        }
    }
    fclose(mounts);
    return result;
}

/**
 * print why a file system needs a check.
 * @return false if it does not need one.
 */
static bool needs_check(const fsck_t *fsck)
{
    uint16_t state = fsck->super.state;
    int16_t max_mounts = (int16_t)fsck->super.max_mnt_count; // 0 or -1: no limit
    if (state & STATE_ERROR)
    {
        printf("%s has an error that was found earlier\n", fsck->name);
        return true;
    }
    if (!(state & STATE_VALID))
    {
        printf("%s was not unmounted cleanly\n", fsck->name);
        return true;
    }
    if (max_mounts > 0 && fsck->super.mnt_count >= max_mounts)
    {
        printf("%s was mounted %u times without a check\n", fsck->name,
               (unsigned)fsck->super.mnt_count);
        return true;
    }
    return fsck->from_backup;
}

int main(int argc, char **argv)
{
    bool force = false;
    fsck_mode_t mode = FSCK_CHECK;
    uint32_t modes_given = 0;
    int option;
    while ((option = getopt(argc, argv, "fnpy")) != -1)
    {
        switch (option)
        {
        case 'f':
            force = true;
            continue;
        case 'n':
            mode = FSCK_CHECK;
            break;
        case 'p':
            mode = FSCK_PREEN;
            break;
        case 'y':
            mode = FSCK_REPAIR;
            break;
        default:
            return usage();
        }
        modes_given++;
    }
    if (optind != argc - 1 || modes_given > 1)
    {
        return usage();
    }

    const char *path = argv[optind];
    mounted_t mounted = find_mount(path);
    if (mounted != MOUNTED_NO && mode != FSCK_CHECK)
    {
        // the kernel would go on with its old copy of the structures, and
        // write it over the repairs
        fprintf(stderr, "fsck.ext2: %s %s: it cannot be repaired now\n", path,
                mounted == MOUNTED_RW ? "is mounted for writes" : "can be mounted");
        return FSCK_FAILED;
    }

    fsck_t fsck;
    int status = FSCK_FAILED;
    if (fsck_open(&fsck, path, mode, stdout))
    {
        if (mounted == MOUNTED_RW)
        {
            printf("%s is mounted: a change during the check can look like a problem\n", path);
            force = true;
        }
        if (needs_check(&fsck) || force)
        {
            status = fsck_check(&fsck);
        }
        else
        {
            printf("%s: clean\n", path);
            status = FSCK_OK;
        }
    }
    fsck_close(&fsck);
    return status;
}
