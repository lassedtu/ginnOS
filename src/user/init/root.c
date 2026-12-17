/**
 * @file root.c
 * @brief init: the check of the root file system at boot, as Linux does it.
 *
 * the kernel mounts the root read-only. while nothing writes to it,
 * "fsck.ext2 -p" checks it, if it was not unmounted cleanly, and repairs
 * what loses no data. then init allows the writes. after a repair the
 * computer restarts instead, because files that are open can have moved.
 * when fsck.ext2 cannot repair the problems, a person has to decide: init
 * starts a shell.
 */

#include "root.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <unistd.h>

#define FSCK "/bin/fsck.ext2"

// the exit status of fsck.ext2, and of a child that cannot run it
#define FSCK_OK       0
#define FSCK_REPAIRED 1
#define FSCK_MISSING  127

/**
 * find the root in /proc/mounts.
 * @param device gets the name of its device in /dev.
 * @param read_only gets true if it is read-only.
 * @return false if /proc/mounts cannot be read.
 */
static bool find_root(char device[64], bool *read_only)
{
    FILE *mounts = fopen("/proc/mounts", "r");
    if (!mounts)
    {
        return false;
    }
    bool found = false;
    char line[512];
    while (!found && fgets(line, sizeof(line), mounts))
    {
        char directory[256];
        char options[64];
        found = sscanf(line, "%63s %255s %*s %63s", device, directory, options) == 3 &&
                strcmp(directory, "/") == 0;
        if (found)
        {
            *read_only = strncmp(options, "ro", 2) == 0;
        }
    }
    fclose(mounts);
    return found;
}

/** wait for one process, and reap the others that end before it. */
static int wait_for(pid_t pid)
{
    int status;
    pid_t ended;
    do
    {
        ended = wait(&status);
    } while (ended != pid && (ended > 0 || errno == EINTR));
    return ended == pid ? status : -1;
}

/** run the check. @return its exit status, or -1 if it did not end by itself. */
static int check_device(const char *device)
{
    char path[80];
    snprintf(path, sizeof(path), "/dev/%s", device);
    pid_t pid = fork();
    if (pid < 0)
    {
        return -1;
    }
    if (pid == 0)
    {
        char *argv[] = {"fsck.ext2", "-p", path, NULL};
        char *envp[] = {"PATH=/bin", NULL};
        execve(FSCK, argv, envp);
        _exit(FSCK_MISSING);
    }
    int status = wait_for(pid);
    return status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void restart(void)
{
    reboot(RB_AUTOBOOT);
    printf("init: cannot restart: %s\n", strerror(errno));
    for (;;)
    {
        pause();
    }
}

/**
 * let a person repair the root. the boot goes on if they allow the writes,
 * else the computer restarts when the shell ends.
 */
static void repair_by_hand(const char *device)
{
    printf("\n"
           "The disk has problems that cannot be repaired automatically.\n"
           "It is read-only, so nothing more can be damaged.\n"
           "\n"
           "  fsck.ext2 -f /dev/%s     show the problems\n"
           "  fsck.ext2 -y /dev/%s     repair them; damaged files can lose data\n"
           "  exit                       restart the computer\n"
           "\n"
           "To start without a repair: mount -o remount,rw / and then exit.\n"
           "\n",
           device, device);
    pid_t shell = start_shell();
    if (shell > 0)
    {
        wait_for(shell);
    }

    char name[64];
    bool read_only = true;
    if (!find_root(name, &read_only) || read_only)
    {
        restart();
    }
}

void prepare_root(void)
{
    char device[64];
    bool read_only;
    if (!find_root(device, &read_only) || !read_only)
    {
        return; // "rw" on the kernel command line
    }

    // a root in RAM is a new copy at each boot: a repair would be lost
    int status = strcmp(device, "ram0") == 0 ? FSCK_OK : check_device(device);
    switch (status)
    {
    case FSCK_MISSING:
        printf("init: cannot run %s; the disk is not checked\n", FSCK);
        break;
    case FSCK_OK:
        break;
    case FSCK_REPAIRED:
        printf("init: the disk was repaired; the computer restarts\n");
        restart();
        break;
    default:
        repair_by_hand(device);
        return;
    }
    if (mount(NULL, "/", NULL, MS_REMOUNT, NULL) != 0)
    {
        printf("init: the disk stays read-only: %s\n", strerror(errno));
    }
}
