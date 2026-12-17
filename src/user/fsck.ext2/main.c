/**
 * fsck.ext2: check an ext2 file system.
 *
 *   fsck.ext2 [-f] [-n] DEVICE
 *
 * it only reads, and reports the problems that it finds. a file system
 * that was unmounted cleanly is not checked, unless -f is given. -n (change
 * nothing) is what it always does; it is there for the habits of e2fsck.
 */

#include "fsck.h"

#include <string.h>
#include <unistd.h>

static int usage(void)
{
    fputs("usage: fsck.ext2 [-f] [-n] DEVICE\n"
          "  -f  check a file system that is marked clean too\n"
          "  -n  change nothing (always the case)\n",
          stderr);
    return FSCK_BAD_USAGE;
}

/**
 * true if a device in /dev is mounted for writes. /proc/mounts has the name
 * without /dev/ in the first field, and "ro" or "rw" in the fourth.
 */
static bool is_mounted_rw(const char *path)
{
    if (strncmp(path, "/dev/", 5) != 0)
    {
        return false;
    }
    FILE *mounts = fopen("/proc/mounts", "r");
    if (!mounts)
    {
        return false;
    }
    bool found = false;
    char line[512];
    while (!found && fgets(line, sizeof(line), mounts))
    {
        char source[64];
        char mode[16];
        found = sscanf(line, "%63s %*s %*s %15s", source, mode) == 2 &&
                strcmp(source, path + 5) == 0 && strncmp(mode, "rw", 2) == 0;
    }
    fclose(mounts);
    return found;
}

int main(int argc, char **argv)
{
    bool force = false;
    int option;
    while ((option = getopt(argc, argv, "fn")) != -1)
    {
        if (option == 'f')
        {
            force = true;
        }
        else if (option != 'n')
        {
            return usage();
        }
    }
    if (optind != argc - 1)
    {
        return usage();
    }

    const char *path = argv[optind];
    bool mounted = is_mounted_rw(path);
    fsck_t fsck;
    int status = FSCK_FAILED;
    if (fsck_open(&fsck, path, stdout))
    {
        uint16_t state = fsck.super.state;
        if (mounted)
        {
            printf("%s is mounted: a change during the check can look like a problem\n", path);
        }
        else if (state & STATE_ERROR)
        {
            printf("%s has an error that the kernel found\n", path);
        }
        else if (!(state & STATE_VALID))
        {
            printf("%s was not unmounted cleanly\n", path);
        }

        if (!force && !mounted && state == STATE_VALID)
        {
            printf("%s: clean\n", path);
            status = FSCK_OK;
        }
        else
        {
            status = fsck_check(&fsck);
        }
    }
    fsck_close(&fsck);
    return status;
}
