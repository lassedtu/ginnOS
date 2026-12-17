/**
 * mount: list the mounted file systems, or allow the writes to one.
 *
 *   mount
 *   mount -o remount,rw DIRECTORY
 *
 * the second form is for root, in the shell that init starts when the disk
 * has problems. the kernel makes all the mounts itself, so there is no
 * other form.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

static int usage(void)
{
    fputs("usage: mount\n"
          "       mount -o remount,rw DIRECTORY\n",
          stderr);
    return 1;
}

/** print /proc/mounts in the form that mount has on Linux. */
static int list_mounts(void)
{
    FILE *mounts = fopen("/proc/mounts", "r");
    if (!mounts)
    {
        fprintf(stderr, "mount: /proc/mounts: %s\n", strerror(errno));
        return 1;
    }
    char line[512];
    while (fgets(line, sizeof(line), mounts))
    {
        char source[64];
        char directory[256];
        char type[32];
        char options[64];
        if (sscanf(line, "%63s %255s %31s %63s", source, directory, type, options) == 4)
        {
            printf("%s on %s type %s (%s)\n", source, directory, type, options);
        }
    }
    fclose(mounts);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1)
    {
        return list_mounts();
    }

    const char *options = NULL;
    int option;
    while ((option = getopt(argc, argv, "o:")) != -1)
    {
        if (option != 'o')
        {
            return usage();
        }
        options = optarg;
    }
    if (!options || optind != argc - 1)
    {
        return usage();
    }
    if (strcmp(options, "remount,rw") != 0 && strcmp(options, "rw,remount") != 0)
    {
        fprintf(stderr, "mount: the options \"%s\" are not supported\n", options);
        return 1;
    }
    if (mount(NULL, argv[optind], NULL, MS_REMOUNT, NULL) != 0)
    {
        fprintf(stderr, "mount: %s: %s\n", argv[optind], strerror(errno));
        return 1;
    }
    return 0;
}
