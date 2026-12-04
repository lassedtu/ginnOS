/**
 * @file query.c
 * @brief librat: the queries. the installed packages, their fields and
 *        files, the owner of a path, and the check of installed files.
 */

#include "internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/** a path of the record of a package: installed/<name>/<file> */
static char *record_path(const rat_t *rat, const char *name, const char *file)
{
    char rel[128];
    snprintf(rel, sizeof(rel), RAT_DB_DIR "/installed/%s/%s", name, file);
    return rat_path(rat, rel);
}

int rat_info(rat_t *rat, const char *name, rat_info_t *info_out, rat_error_t *err)
{
    memset(info_out, 0, sizeof(*info_out));
    if (!rat_name_ok(name))
    {
        return rat_fail(err, "\"%s\" is not a package name", name);
    }
    char *path = record_path(rat, name, "info");
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    char *text = rat_read_file(path, RAT_RATINFO_MAX, NULL);
    int e = errno;
    free(path);
    if (!text)
    {
        return e == ENOENT ? rat_fail(err, "the package %s is not installed", name)
                           : rat_fail(err, "cannot read the record of %s: %s", name, strerror(e));
    }
    int result = rat_parse_info(text, info_out, err);
    free(text);
    if (result == 0 && strcmp(info_out->name, name) != 0)
    {
        rat_info_free(info_out);
        result = rat_fail(err, "the record of %s has another name", name);
    }
    return result;
}

int rat_set_reason(rat_t *rat, const char *name, bool as_depend, rat_error_t *err)
{
    if (!rat->writable)
    {
        return rat_fail(err, "the root is open for queries only");
    }
    rat_info_t info;
    if (rat_info(rat, name, &info, err) != 0)
    {
        return -1;
    }
    rat_info_free(&info);
    char *path = record_path(rat, name, "info");
    char *text = path ? rat_read_file(path, RAT_RATINFO_MAX, NULL) : NULL;
    conf_t *conf = text ? conf_from_text(NULL, text) : NULL;
    char *changed = NULL;
    if (conf && conf_set(conf, "package", "reason", as_depend ? "depend" : "user") == 0)
    {
        changed = conf_user_text(conf);
    }
    int result = 0;
    if (!changed)
    {
        result = rat_fail(err, "cannot read the record of %s", name);
    }
    else if (rat_write_file(path, changed, strlen(changed), 0644) != 0)
    {
        result = rat_fail(err, "cannot write the record of %s: %s", name, strerror(errno));
    }
    free(changed);
    conf_free(conf);
    free(text);
    free(path);
    return result;
}

int rat_files(rat_t *rat, const char *name, rat_entry_t **entries_out, int *count_out,
              rat_error_t *err)
{
    *entries_out = NULL;
    *count_out = 0;
    rat_info_t info;
    if (rat_info(rat, name, &info, err) != 0)
    {
        return -1;
    }
    rat_info_free(&info);
    char *path = record_path(rat, name, "files");
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    int result = rat_read_files_record(path, entries_out, count_out, err);
    free(path);
    return result;
}

static int compare_infos(const void *a, const void *b)
{
    return strcmp(((const rat_info_t *)a)->name, ((const rat_info_t *)b)->name);
}

int rat_list(rat_t *rat, rat_info_t **infos_out, int *count_out, rat_error_t *err)
{
    *infos_out = NULL;
    *count_out = 0;
    char *path = rat_path(rat, RAT_DB_DIR "/installed");
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    DIR *dir = opendir(path);
    int e = errno;
    free(path);
    if (!dir)
    {
        return e == ENOENT ? 0 : rat_fail(err, "cannot read the installed packages: %s",
                                          strerror(e));
    }

    rat_info_t *infos = NULL;
    int count = 0;
    int capacity = 0;
    int result = 0;
    struct dirent *entry;
    while (result == 0 && (entry = readdir(dir)) != NULL)
    {
        if (!rat_name_ok(entry->d_name))
        {
            continue;
        }
        if (count == capacity)
        {
            capacity = capacity ? capacity * 2 : 16;
            rat_info_t *grown = realloc(infos, (size_t)capacity * sizeof(*grown));
            if (!grown)
            {
                result = rat_fail(err, "out of memory");
                break;
            }
            infos = grown;
        }
        if (rat_info(rat, entry->d_name, &infos[count], err) == 0)
        {
            count++;
        }
        else
        {
            result = -1;
        }
    }
    closedir(dir);
    if (result != 0)
    {
        rat_infos_free(infos, count);
        return -1;
    }
    if (count > 1)
    {
        qsort(infos, (size_t)count, sizeof(*infos), compare_infos);
    }
    *infos_out = infos;
    *count_out = count;
    return 0;
}

int rat_owner(rat_t *rat, const char *path, char name_out[RAT_NAME_MAX + 1], rat_error_t *err)
{
    name_out[0] = '\0';
    if (path[0] != '/')
    {
        return rat_fail(err, "%s: give an absolute path", path);
    }
    char rel[RAT_PATH_MAX + 1];
    if (path[1] == '\0')
    {
        return 0; // the root folder is part of the base system
    }
    if (rat_check_path(path + 1, rel) != NULL)
    {
        return rat_fail(err, "%s: not a path that a package can have", path);
    }

    rat_owners_t owners;
    if (rat_owners_load(rat, &owners, err) != 0)
    {
        return -1;
    }
    int count;
    const rat_owned_t *owned = rat_owners_find(&owners, rel, &count);
    int result = count > 0 ? 0 : rat_fail(err, "no package owns %s", path);
    // a package before the base, when both have the folder
    for (int i = 0; i < count; i++)
    {
        if (owned[i].owner)
        {
            snprintf(name_out, RAT_NAME_MAX + 1, "%s", owned[i].owner);
            break;
        }
    }
    rat_owners_free(&owners);
    return result;
}

/** compare one entry with the disk. @return true if it is the same */
static bool verify_entry(rat_t *rat, const rat_entry_t *entry, rat_note_t note, void *context)
{
    char *path = rat_path(rat, entry->path);
    if (!path)
    {
        rat_say(note, context, "/%s: out of memory", entry->path);
        return false;
    }
    struct stat st;
    bool same = false;
    if (lstat(path, &st) != 0)
    {
        rat_say(note, context, "/%s: missing", entry->path);
    }
    else if ((entry->type == RAT_ENTRY_DIR && !S_ISDIR(st.st_mode)) ||
             (entry->type == RAT_ENTRY_FILE && !S_ISREG(st.st_mode)) ||
             (entry->type == RAT_ENTRY_LINK && !S_ISLNK(st.st_mode)))
    {
        rat_say(note, context, "/%s: not a %s", entry->path,
                entry->type == RAT_ENTRY_DIR    ? "folder"
                : entry->type == RAT_ENTRY_FILE ? "file"
                                                : "symbolic link");
    }
    else if (entry->type == RAT_ENTRY_LINK)
    {
        char target[256];
        ssize_t n = readlink(path, target, sizeof(target) - 1);
        target[n > 0 ? n : 0] = '\0';
        same = n > 0 && strcmp(target, entry->target) == 0;
        if (!same)
        {
            rat_say(note, context, "/%s: points to another target", entry->path);
        }
    }
    else if ((st.st_mode & 0777) != entry->mode)
    {
        rat_say(note, context, "/%s: permissions %04o, not %04o", entry->path,
                (unsigned)(st.st_mode & 0777), (unsigned)entry->mode);
    }
    else if (entry->type == RAT_ENTRY_FILE)
    {
        uint8_t sha[32];
        same = rat_sha256_file(path, sha, NULL) == 0 && memcmp(sha, entry->sha256, 32) == 0;
        if (!same)
        {
            rat_say(note, context, "/%s: changed", entry->path);
        }
    }
    else
    {
        same = true;
    }
    free(path);
    return same;
}

int rat_verify(rat_t *rat, const char *name, rat_note_t note, void *context, int *problems_out,
               rat_error_t *err)
{
    *problems_out = 0;
    rat_entry_t *entries;
    int count;
    if (rat_files(rat, name, &entries, &count, err) != 0)
    {
        return -1;
    }
    for (int i = 0; i < count; i++)
    {
        if (!verify_entry(rat, &entries[i], note, context))
        {
            (*problems_out)++;
        }
    }
    rat_entries_free(entries, count);
    return 0;
}
