/**
 * @file db.c
 * @brief librat: the database files. the record of the files of a
 *        package, and the owners of all paths.
 *
 * a files record has one line for each folder, file and link, sorted by
 * path, with four fields that a tab separates:
 *
 *     d	0755	-	usr/bin
 *     f	0755	<SHA-256 in hex>	usr/bin/lua
 *     l	0777	lua	usr/bin/lua5.4
 *
 * a path and a link target cannot have a tab or a line break (the reader
 * of package files refuses control characters), so the format needs no
 * escapes.
 */

#include "internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

/** the largest files record and base.files */
#define RECORD_MAX (64u * 1024 * 1024)

/** parse one line of a files record. @return 0, or -1 */
static int parse_record_line(char *line, rat_entry_t *entry)
{
    char *fields[4];
    for (int i = 0; i < 4; i++)
    {
        fields[i] = line;
        char *tab = i < 3 ? strchr(line, '\t') : NULL;
        if (i < 3 && !tab)
        {
            return -1;
        }
        if (tab)
        {
            *tab = '\0';
            line = tab + 1;
        }
    }
    char normal[RAT_PATH_MAX + 1];
    if (strlen(fields[0]) != 1 || rat_check_path(fields[3], normal) != NULL ||
        strcmp(normal, fields[3]) != 0)
    {
        return -1;
    }
    char *end;
    unsigned long mode = strtoul(fields[1], &end, 8);
    if (*end != '\0' || end == fields[1] || mode > 0777)
    {
        return -1;
    }

    memset(entry, 0, sizeof(*entry));
    entry->type = fields[0][0];
    entry->mode = (uint32_t)mode;
    if (entry->type == RAT_ENTRY_FILE)
    {
        if (rat_unhex(fields[2], entry->sha256) != 0)
        {
            return -1;
        }
    }
    else if (entry->type == RAT_ENTRY_LINK)
    {
        if (rat_check_link(fields[3], fields[2]) != NULL)
        {
            return -1;
        }
        entry->target = rat_strdup(fields[2]);
        if (!entry->target)
        {
            return -1;
        }
    }
    else if (entry->type != RAT_ENTRY_DIR || strcmp(fields[2], "-") != 0)
    {
        return -1;
    }
    entry->path = rat_strdup(fields[3]);
    if (!entry->path)
    {
        rat_entry_clear(entry);
        return -1;
    }
    return 0;
}

int rat_read_files_record(const char *path, rat_entry_t **entries_out, int *count_out,
                          rat_error_t *err)
{
    *entries_out = NULL;
    *count_out = 0;
    char *text = rat_read_file(path, RECORD_MAX, NULL);
    if (!text)
    {
        return rat_fail(err, "cannot read %s: %s", path, strerror(errno));
    }
    int lines = 0;
    for (const char *p = text; *p; p++)
    {
        lines += *p == '\n';
    }
    rat_entry_t *entries = calloc((size_t)lines + 1, sizeof(*entries));
    if (!entries)
    {
        free(text);
        return rat_fail(err, "out of memory");
    }
    int count = 0;
    int line_number = 0;
    for (char *line = text; *line;)
    {
        char *newline = strchr(line, '\n');
        if (!newline)
        {
            break; // the last line has no '\n': the file is not complete
        }
        *newline = '\0';
        line_number++;
        if (parse_record_line(line, &entries[count]) != 0)
        {
            rat_entries_free(entries, count);
            free(text);
            return rat_fail(err, "%s: line %d is damaged", path, line_number);
        }
        count++;
        line = newline + 1;
    }
    free(text);
    rat_sort_entries(entries, count);
    *entries_out = entries;
    *count_out = count;
    return 0;
}

char *rat_files_record_text(const rat_entry_t *entries, int count)
{
    size_t size = 1;
    for (int i = 0; i < count; i++)
    {
        size += strlen(entries[i].path) + 80 + (entries[i].target ? strlen(entries[i].target) : 0);
    }
    char *text = malloc(size);
    if (!text)
    {
        return NULL;
    }
    size_t used = 0;
    for (int i = 0; i < count; i++)
    {
        const rat_entry_t *e = &entries[i];
        char third[65];
        if (e->type == RAT_ENTRY_FILE)
        {
            rat_hex(e->sha256, third);
        }
        else
        {
            snprintf(third, sizeof(third), "-");
        }
        used += (size_t)snprintf(text + used, size - used, "%c\t%04o\t%s\t%s\n", e->type,
                                 (unsigned)e->mode,
                                 e->type == RAT_ENTRY_LINK ? e->target : third, e->path);
    }
    text[used] = '\0';
    return text;
}

/** keep a string for the owners, so rat_owners_free releases it */
static char *keep_string(rat_owners_t *owners, char *s)
{
    if (!s)
    {
        return NULL;
    }
    char **grown = realloc(owners->strings, (size_t)(owners->string_count + 1) * sizeof(char *));
    if (!grown)
    {
        free(s);
        return NULL;
    }
    owners->strings = grown;
    owners->strings[owners->string_count++] = s;
    return s;
}

/** add one owner of a path. @return 0, or -1 (no memory) */
static int add_owned(rat_owners_t *owners, int *capacity, const char *path, const char *owner,
                     char type)
{
    if (owners->count == *capacity)
    {
        int bigger = *capacity ? *capacity * 2 : 1024;
        rat_owned_t *grown = realloc(owners->items, (size_t)bigger * sizeof(*grown));
        if (!grown)
        {
            return -1;
        }
        owners->items = grown;
        *capacity = bigger;
    }
    owners->items[owners->count++] = (rat_owned_t){.path = path, .owner = owner, .type = type};
    return 0;
}

/** add the paths of base.files. a missing file adds none */
static int load_base(rat_t *rat, rat_owners_t *owners, int *capacity, rat_error_t *err)
{
    char *path = rat_path(rat, RAT_DB_DIR "/base.files");
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    char *text = rat_read_file(path, RECORD_MAX, NULL);
    if (!text)
    {
        int e = errno;
        free(path);
        return e == ENOENT ? 0 : rat_fail(err, "cannot read base.files: %s", strerror(e));
    }
    free(path);
    if (!keep_string(owners, text))
    {
        return rat_fail(err, "out of memory");
    }
    for (char *line = text; *line;)
    {
        char *newline = strchr(line, '\n');
        if (newline)
        {
            *newline = '\0';
        }
        if (*line != '\0' && *line != '#' && add_owned(owners, capacity, line, NULL, 0) != 0)
        {
            return rat_fail(err, "out of memory");
        }
        if (!newline)
        {
            break;
        }
        line = newline + 1;
    }
    return 0;
}

/** add the paths of one installed package */
static int load_package(rat_t *rat, rat_owners_t *owners, int *capacity, const char *name,
                        rat_error_t *err)
{
    char rel[128];
    snprintf(rel, sizeof(rel), RAT_DB_DIR "/installed/%s/files", name);
    char *path = rat_path(rat, rel);
    if (!path)
    {
        return rat_fail(err, "out of memory");
    }
    rat_entry_t *entries;
    int count;
    int result = rat_read_files_record(path, &entries, &count, err);
    free(path);
    if (result != 0)
    {
        return -1;
    }
    char *owner = keep_string(owners, rat_strdup(name));
    for (int i = 0; owner && i < count; i++)
    {
        // the owners take the path; the rest of the entry is released
        char *kept = keep_string(owners, entries[i].path);
        entries[i].path = NULL;
        if (!kept || add_owned(owners, capacity, kept, owner, entries[i].type) != 0)
        {
            owner = NULL;
        }
    }
    rat_entries_free(entries, count);
    return owner ? 0 : rat_fail(err, "out of memory");
}

static int compare_owned(const void *a, const void *b)
{
    return strcmp(((const rat_owned_t *)a)->path, ((const rat_owned_t *)b)->path);
}

int rat_owners_load(rat_t *rat, rat_owners_t *owners, rat_error_t *err)
{
    memset(owners, 0, sizeof(*owners));
    int capacity = 0;
    if (load_base(rat, owners, &capacity, err) != 0)
    {
        rat_owners_free(owners);
        return -1;
    }
    char *dir_path = rat_path(rat, RAT_DB_DIR "/installed");
    DIR *dir = dir_path ? opendir(dir_path) : NULL;
    free(dir_path);
    if (dir)
    {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL)
        {
            if (!rat_name_ok(entry->d_name))
            {
                continue;
            }
            if (load_package(rat, owners, &capacity, entry->d_name, err) != 0)
            {
                closedir(dir);
                rat_owners_free(owners);
                return -1;
            }
        }
        closedir(dir);
    }
    if (owners->count > 1)
    {
        qsort(owners->items, (size_t)owners->count, sizeof(rat_owned_t), compare_owned);
    }
    return 0;
}

void rat_owners_free(rat_owners_t *owners)
{
    for (int i = 0; i < owners->string_count; i++)
    {
        free(owners->strings[i]);
    }
    free(owners->strings);
    free(owners->items);
    memset(owners, 0, sizeof(*owners));
}

const rat_owned_t *rat_owners_find(const rat_owners_t *owners, const char *path, int *count_out)
{
    *count_out = 0;
    rat_owned_t key = {.path = path};
    const rat_owned_t *found = owners->count
                                   ? bsearch(&key, owners->items, (size_t)owners->count,
                                             sizeof(key), compare_owned)
                                   : NULL;
    if (!found)
    {
        return NULL;
    }
    while (found > owners->items && strcmp(found[-1].path, path) == 0)
    {
        found--;
    }
    const rat_owned_t *end = found;
    while (end < owners->items + owners->count && strcmp(end->path, path) == 0)
    {
        end++;
    }
    *count_out = (int)(end - found);
    return found;
}

bool rat_owned_by_other(const rat_owners_t *owners, const char *path, const char *name)
{
    int count;
    const rat_owned_t *owned = rat_owners_find(owners, path, &count);
    for (int i = 0; i < count; i++)
    {
        if (!owned[i].owner || strcmp(owned[i].owner, name) != 0)
        {
            return true;
        }
    }
    return false;
}
