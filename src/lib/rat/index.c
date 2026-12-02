/**
 * @file index.c
 * @brief librat: the package index of the repository (index.conf).
 *
 * the index is a libconf file. the keys before the first section are
 * about the whole index; each section is one package, with the fields of
 * .RATINFO and the file, its size and its SHA-256:
 *
 *     generated = 2026-12-02
 *     sequence = 7
 *     arch = i686
 *
 *     [lua]
 *     name = lua
 *     version = 5.4.9
 *     release = 1
 *     arch = i686
 *     file = lua-5.4.9-1-i686.rat
 *     size = 119010
 *     sha256 = 3c9e...
 *     installed_size = 223507
 *     description = The Lua programming language interpreter
 *     licence = MIT
 *
 * the parser checks every field, because the index decides which file
 * rat downloads and which SHA-256 it must have.
 */

#include "internal.h"

#include <stdlib.h>
#include <string.h>

/** the most packages in an index */
#define INDEX_PACKAGES_MAX 65536

/** the largest package file that an index can give */
#define PACKAGE_SIZE_MAX (UINT64_C(1) << 40)

/**
 * the days from 1970-01-01 to a date "YYYY-MM-DD".
 * @return 0, or -1 if the text is not a correct date.
 */
static int parse_date(const char *text, int64_t *days_out)
{
    int year;
    int month;
    int day;
    char end;
    if (strlen(text) != 10 || sscanf(text, "%4d-%2d-%2d%c", &year, &month, &day, &end) != 3 ||
        year < 1970 || month < 1 || month > 12 || day < 1 || day > 31)
    {
        return -1;
    }
    // the days from the civil calendar (the algorithm of H. Hinnant)
    int y = month <= 2 ? year - 1 : year;
    int era = y / 400;
    int year_of_era = y - era * 400;
    int day_of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    *days_out = (int64_t)era * 146097 + day_of_era - 719468;
    return 0;
}

/** read the fields of one package section. @return 0, or -1 */
static int parse_package(const conf_t *conf, const char *section, const char *arch,
                         rat_remote_t *remote, rat_error_t *err)
{
    memset(remote, 0, sizeof(*remote));
    char where[RAT_NAME_MAX + 32];
    snprintf(where, sizeof(where), "index.conf [%.*s]", RAT_NAME_MAX, section);
    if (!rat_name_ok(section))
    {
        return rat_fail(err, "%s: the section name is not a package name", where);
    }
    if (rat_info_from_conf(conf, section, where, &remote->info, err) != 0)
    {
        return -1;
    }
    int result = -1;
    if (strcmp(remote->info.name, section) != 0)
    {
        rat_fail(err, "%s: the name is not the name of the section", where);
        goto done;
    }
    if (strcmp(remote->info.arch, arch) != 0 && strcmp(remote->info.arch, "any") != 0)
    {
        rat_fail(err, "%s: the package is for %s, not %s", where, remote->info.arch, arch);
        goto done;
    }

    char expected[RAT_NAME_MAX + RAT_VERSION_MAX + RAT_ARCH_MAX + 32];
    snprintf(expected, sizeof(expected), "%s-%s-%ld-%s.rat", remote->info.name,
             remote->info.version, remote->info.release, remote->info.arch);
    const char *file = conf_get(conf, section, "file", NULL);
    if (!file || strcmp(file, expected) != 0)
    {
        rat_fail(err, "%s: the field \"file\" must be %s", where, expected);
        goto done;
    }
    if (rat_parse_number(conf_get(conf, section, "size", NULL), PACKAGE_SIZE_MAX,
                         &remote->size) != 0 ||
        remote->size == 0)
    {
        rat_fail(err, "%s: the field \"size\" is missing or not a correct size", where);
        goto done;
    }
    const char *sha = conf_get(conf, section, "sha256", NULL);
    if (!sha || rat_unhex(sha, remote->sha256) != 0)
    {
        rat_fail(err, "%s: the field \"sha256\" is missing or not 64 hexadecimal digits",
                 where);
        goto done;
    }
    remote->file = rat_strdup(file);
    if (!remote->file)
    {
        rat_fail(err, "out of memory");
        goto done;
    }
    result = 0;

done:
    if (result != 0)
    {
        rat_remote_clear(remote);
    }
    return result;
}

static int compare_remotes(const void *a, const void *b)
{
    return strcmp(((const rat_remote_t *)a)->info.name, ((const rat_remote_t *)b)->info.name);
}

int rat_index_parse(const char *text, const char *arch, rat_index_t *index, rat_error_t *err)
{
    memset(index, 0, sizeof(*index));
    conf_t *conf = conf_from_text(NULL, text);
    if (!conf)
    {
        return rat_fail(err, "out of memory");
    }

    int result = -1;
    const char *generated = conf_get(conf, "", "generated", NULL);
    const char *index_arch = conf_get(conf, "", "arch", NULL);
    if (!generated || parse_date(generated, &index->generated_days) != 0)
    {
        rat_fail(err, "index.conf: the field \"generated\" is missing or not a date");
        goto done;
    }
    snprintf(index->generated, sizeof(index->generated), "%s", generated);
    if (rat_parse_number(conf_get(conf, "", "sequence", NULL), UINT64_MAX, &index->sequence) !=
            0 ||
        index->sequence == 0)
    {
        rat_fail(err, "index.conf: the field \"sequence\" is missing or not a positive number");
        goto done;
    }
    if (!index_arch || strcmp(index_arch, arch) != 0)
    {
        rat_fail(err, "index.conf: the index is for %s, not %s",
                 index_arch ? index_arch : "no architecture", arch);
        goto done;
    }

    int sections = 0;
    while (conf_section(conf, sections))
    {
        sections++;
    }
    if (sections > INDEX_PACKAGES_MAX)
    {
        rat_fail(err, "index.conf: more than %d packages", INDEX_PACKAGES_MAX);
        goto done;
    }
    index->packages = calloc(sections ? (size_t)sections : 1, sizeof(*index->packages));
    if (!index->packages)
    {
        rat_fail(err, "out of memory");
        goto done;
    }
    for (int i = 0; i < sections; i++)
    {
        if (parse_package(conf, conf_section(conf, i), arch, &index->packages[i], err) != 0)
        {
            goto done;
        }
        index->count++;
    }
    // conf_section gives each name one time, so the names are different
    qsort(index->packages, (size_t)index->count, sizeof(*index->packages), compare_remotes);
    result = 0;

done:
    conf_free(conf);
    if (result != 0)
    {
        rat_index_free(index);
    }
    return result;
}

void rat_remote_clear(rat_remote_t *remote)
{
    rat_info_free(&remote->info);
    free(remote->file);
    remote->file = NULL;
}

void rat_index_free(rat_index_t *index)
{
    for (int i = 0; index->packages && i < index->count; i++)
    {
        rat_remote_clear(&index->packages[i]);
    }
    free(index->packages);
    index->packages = NULL;
    index->count = 0;
}

const rat_remote_t *rat_index_find(const rat_index_t *index, const char *name)
{
    int low = 0;
    int high = index->count - 1;
    while (low <= high)
    {
        int middle = low + (high - low) / 2;
        int order = strcmp(name, index->packages[middle].info.name);
        if (order == 0)
        {
            return &index->packages[middle];
        }
        if (order < 0)
        {
            high = middle - 1;
        }
        else
        {
            low = middle + 1;
        }
    }
    return NULL;
}

/** true if part is in text, without a difference between capitals and small letters */
static bool contains_word(const char *text, const char *part)
{
    size_t n = strlen(part);
    for (; *text; text++)
    {
        size_t i = 0;
        while (i < n && text[i] && (text[i] | 0x20) == (part[i] | 0x20))
        {
            i++;
        }
        if (i == n)
        {
            return true;
        }
    }
    return n == 0;
}

bool rat_remote_matches(const rat_remote_t *remote, const char *word)
{
    return contains_word(remote->info.name, word) ||
           contains_word(remote->info.description, word);
}

/** the edit distance of two short strings, at most 9 */
static int distance(const char *a, const char *b)
{
    size_t na = strlen(a);
    size_t nb = strlen(b);
    if (na > RAT_NAME_MAX || nb > RAT_NAME_MAX)
    {
        return 9;
    }
    int row[RAT_NAME_MAX + 1];
    for (size_t j = 0; j <= nb; j++)
    {
        row[j] = (int)j;
    }
    for (size_t i = 1; i <= na; i++)
    {
        int diagonal = row[0];
        row[0] = (int)i;
        for (size_t j = 1; j <= nb; j++)
        {
            int above = row[j];
            int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            int best = diagonal + cost;
            best = row[j] + 1 < best ? row[j] + 1 : best;
            best = row[j - 1] + 1 < best ? row[j - 1] + 1 : best;
            row[j] = best;
            diagonal = above;
        }
    }
    return row[nb] < 9 ? row[nb] : 9;
}

int rat_index_similar(const rat_index_t *index, const char *name, const char **names_out,
                      int max)
{
    int found = 0;
    // the names nearest first: distance 1, then 2
    for (int limit = 1; limit <= 2; limit++)
    {
        for (int i = 0; i < index->count && found < max; i++)
        {
            const char *candidate = index->packages[i].info.name;
            int d = distance(name, candidate);
            bool inside = strstr(candidate, name) != NULL && limit == 1;
            if ((d == limit || (inside && d > 2)) && strcmp(candidate, name) != 0)
            {
                names_out[found++] = candidate;
            }
        }
    }
    return found;
}
