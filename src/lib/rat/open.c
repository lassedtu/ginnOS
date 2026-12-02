/**
 * @file open.c
 * @brief librat: open a root folder, the lock, and the root image check.
 */

#include "internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

rat_t *rat_open(const char *root, bool write, rat_error_t *err)
{
    rat_t *rat = calloc(1, sizeof(*rat));
    if (!rat || !(rat->root = rat_strdup(root)))
    {
        free(rat);
        rat_fail(err, "out of memory");
        return NULL;
    }
    rat->lock_fd = -1;
    rat->writable = write;
    size_t length = strlen(rat->root);
    while (length > 0 && rat->root[length - 1] == '/')
    {
        rat->root[--length] = '\0';
    }

    char *db = rat_path(rat, RAT_DB_DIR);
    struct stat st;
    if (!db || stat(db, &st) != 0 || !S_ISDIR(st.st_mode))
    {
        rat_fail(err, "%s is missing: this is not a ginnOS root with packages",
                 db ? db : RAT_DB_DIR);
        free(db);
        rat_close(rat);
        return NULL;
    }
    free(db);

    if (!write)
    {
        rat->pending = rat_txn_pending(rat);
        return rat;
    }

    char *lock = rat_path(rat, RAT_DB_DIR "/lock");
    rat->lock_fd = lock ? open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600) : -1;
    free(lock);
    if (rat->lock_fd < 0)
    {
        rat_fail(err, "cannot open the lock file: %s", strerror(errno));
        rat_close(rat);
        return NULL;
    }
    if (flock(rat->lock_fd, LOCK_EX | LOCK_NB) != 0)
    {
        if (errno == EWOULDBLOCK)
        {
            rat_fail(err, "another rat is changing packages; try again when it is done");
        }
        else
        {
            rat_fail(err, "cannot take the lock: %s", strerror(errno));
        }
        rat_close(rat);
        return NULL;
    }
    if (rat_recover(rat, err) != 0)
    {
        rat_close(rat);
        return NULL;
    }
    return rat;
}

void rat_close(rat_t *rat)
{
    if (!rat)
    {
        return;
    }
    if (rat->lock_fd >= 0)
    {
        close(rat->lock_fd); // this also releases the flock
    }
    free(rat->root);
    free(rat);
}

const char *rat_recovered(const rat_t *rat)
{
    return rat->recovered[0] ? rat->recovered : NULL;
}

bool rat_pending(const rat_t *rat)
{
    return rat->pending;
}

bool rat_root_in_ram(const rat_t *rat)
{
    if (rat->root[0] != '\0')
    {
        return false;
    }
    char *mounts = rat_read_file("/proc/mounts", 65536, NULL);
    if (!mounts)
    {
        return false;
    }
    // a line "<device> / <type> ...": the root is in RAM when the device is ram0
    bool in_ram = false;
    for (char *line = mounts; *line;)
    {
        char *newline = strchr(line, '\n');
        if (newline)
        {
            *newline = '\0';
        }
        char *space = strchr(line, ' ');
        if (space && strncmp(space, " / ", 3) == 0)
        {
            in_ram = strncmp(line, "ram0 ", 5) == 0;
        }
        if (!newline)
        {
            break;
        }
        line = newline + 1;
    }
    free(mounts);
    return in_ram;
}
