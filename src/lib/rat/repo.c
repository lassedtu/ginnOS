/**
 * @file repo.c
 * @brief librat: the repository. update the index, install a package by
 *        name, and the download cache.
 *
 * the repository of this architecture is the url in the section
 * [i686] or [x86_64] of <root>/etc/rat/repos.conf. it has index.conf,
 * index.conf.sig and the package files. rat keeps the last good index in
 * var/lib/rat (index.conf, index.conf.sig) and checks its signature each
 * time it reads it. var/lib/rat/sequence has the largest sequence that
 * rat accepted, so an old index is refused even when the saved index is
 * damaged.
 */

#include "internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define REPOS_FILE    "etc/rat/repos.conf"
#define INDEX_FILE    RAT_DB_DIR "/index.conf"
#define SIG_FILE      RAT_DB_DIR "/index.conf.sig"
#define SEQUENCE_FILE RAT_DB_DIR "/sequence"
#define CACHE_DIR     RAT_DB_DIR "/cache"

/** the largest index and signature that rat downloads */
#define INDEX_MAX     (8u * 1024 * 1024)
#define SIGNATURE_MAX 1024u

/**
 * the URL of the repository of this architecture, without a '/' at the
 * end. @return a string to free, or NULL (err set).
 */
static char *repository_url(const rat_t *rat, rat_error_t *err)
{
    char *path = rat_path(rat, REPOS_FILE);
    if (!path)
    {
        rat_fail(err, "out of memory");
        return NULL;
    }
    char *text = rat_read_file(path, 65536, NULL);
    int e = errno;
    free(path);
    if (!text)
    {
        rat_fail(err, "cannot read /" REPOS_FILE ": %s", strerror(e));
        return NULL;
    }
    conf_t *conf = conf_from_text(NULL, text);
    free(text);
    const char *url = conf ? conf_get(conf, RAT_MACHINE_ARCH, "url", NULL) : NULL;
    char *copy = NULL;
    if (!conf)
    {
        rat_fail(err, "out of memory");
    }
    else if (!url || (strncmp(url, "https://", 8) != 0 && strncmp(url, "file:///", 8) != 0))
    {
        rat_fail(err, "/" REPOS_FILE " has no https:// or file:/// url for " RAT_MACHINE_ARCH);
    }
    else if ((copy = rat_strdup(url)) == NULL)
    {
        rat_fail(err, "out of memory");
    }
    else
    {
        size_t n = strlen(copy);
        while (n > 0 && copy[n - 1] == '/')
        {
            copy[--n] = '\0';
        }
    }
    conf_free(conf);
    return copy;
}

/** "<url>/<file>". @return a string to free, or NULL */
static char *join_url(const char *url, const char *file)
{
    size_t n = strlen(url) + strlen(file) + 2;
    char *joined = malloc(n);
    if (joined)
    {
        snprintf(joined, n, "%s/%s", url, file);
    }
    return joined;
}

/**
 * read an index and its signature, check the signature and parse it.
 * @return 0, or -1. errno is ENOENT when the index file is not there.
 */
static int read_index(const rat_t *rat, const char *index_path, const char *sig_path,
                      rat_index_t *index, rat_error_t *err)
{
    size_t size;
    size_t sig_size;
    char *text = rat_read_file(index_path, INDEX_MAX, &size);
    int e = errno;
    if (!text)
    {
        rat_fail(err, "cannot read the index: %s", strerror(e));
        errno = e;
        return -1;
    }
    char *signature = rat_read_file(sig_path, SIGNATURE_MAX, &sig_size);
    e = errno;
    int result;
    if (!signature)
    {
        result = rat_fail(err, "cannot read the signature of the index: %s", strerror(e));
    }
    else if (rat_signature_check(rat, text, size, signature, sig_size, err) != 0)
    {
        char reason[RAT_ERROR_MAX];
        snprintf(reason, sizeof(reason), "%s", err->message);
        result = rat_fail(err, "index.conf.sig: %s", reason);
    }
    else if (strlen(text) != size)
    {
        result = rat_fail(err, "index.conf: the file has a 0 byte");
    }
    else
    {
        result = rat_index_parse(text, RAT_MACHINE_ARCH, index, err);
    }
    free(signature);
    free(text);
    errno = 0;
    return result;
}

int rat_index_load(rat_t *rat, rat_index_t *index, rat_error_t *err)
{
    memset(index, 0, sizeof(*index));
    char *index_path = rat_path(rat, INDEX_FILE);
    char *sig_path = rat_path(rat, SIG_FILE);
    int result;
    if (!index_path || !sig_path)
    {
        result = rat_fail(err, "out of memory");
    }
    else
    {
        result = read_index(rat, index_path, sig_path, index, err);
        if (result != 0 && errno == ENOENT)
        {
            rat_fail(err, "there is no package index yet; run rat update");
        }
        else if (result != 0)
        {
            size_t n = strlen(err->message);
            snprintf(err->message + n, sizeof(err->message) - n, "; run rat update");
        }
    }
    free(index_path);
    free(sig_path);
    return result;
}

/** the largest sequence that rat accepted, or 0 */
static uint64_t accepted_sequence(rat_t *rat)
{
    uint64_t sequence = 0;
    char *path = rat_path(rat, SEQUENCE_FILE);
    char *text = path ? rat_read_file(path, 64, NULL) : NULL;
    if (text)
    {
        text[strcspn(text, "\n")] = '\0';
        if (rat_parse_number(text, UINT64_MAX, &sequence) != 0)
        {
            sequence = 0;
        }
    }
    free(text);
    free(path);

    rat_index_t saved;
    rat_error_t ignored;
    if (rat_index_load(rat, &saved, &ignored) == 0)
    {
        sequence = saved.sequence > sequence ? saved.sequence : sequence;
        rat_index_free(&saved);
    }
    return sequence;
}

/** rename a file of the database. @return 0, or -1 with errno set */
static int rename_in_db(rat_t *rat, const char *from, const char *to)
{
    char *a = rat_path(rat, from);
    char *b = rat_path(rat, to);
    int result = a && b ? rename(a, b) : -1;
    if (!a || !b)
    {
        errno = ENOMEM;
    }
    free(a);
    free(b);
    return result;
}

/** remove a file of the database, when it is there */
static void unlink_in_db(rat_t *rat, const char *rel)
{
    char *path = rat_path(rat, rel);
    if (path)
    {
        unlink(path);
    }
    free(path);
}

int rat_update(rat_t *rat, rat_progress_t progress, void *context, rat_update_t *result_out,
               rat_error_t *err)
{
    memset(result_out, 0, sizeof(*result_out));
    if (!rat->writable)
    {
        return rat_fail(err, "the root is open for queries only");
    }
    char *url = repository_url(rat, err);
    if (!url)
    {
        return -1;
    }
    char *index_url = join_url(url, "index.conf");
    char *sig_url = join_url(url, "index.conf.sig");
    char *index_new = rat_path(rat, INDEX_FILE ".download");
    char *sig_new = rat_path(rat, SIG_FILE ".download");
    free(url);
    int result = -1;
    rat_index_t fresh = {0};
    if (!index_url || !sig_url || !index_new || !sig_new)
    {
        rat_fail(err, "out of memory");
        goto done;
    }
    if (rat_download(sig_url, sig_new, SIGNATURE_MAX, NULL, NULL, err) != 0 ||
        rat_download(index_url, index_new, INDEX_MAX, progress, context, err) != 0 ||
        read_index(rat, index_new, sig_new, &fresh, err) != 0)
    {
        goto done;
    }

    uint64_t old = accepted_sequence(rat);
    if (fresh.sequence < old)
    {
        rat_fail(err, "the index of the repository is older than the one rat has (sequence %llu, "
                      "not %llu or more); the old index stays",
                 (unsigned long long)fresh.sequence, (unsigned long long)old);
        goto done;
    }

    // the sequence first: a power cut after it leaves an index that the
    // next update replaces, and never lets an older index in
    char text[32];
    snprintf(text, sizeof(text), "%llu\n", (unsigned long long)fresh.sequence);
    char *sequence_path = rat_path(rat, SEQUENCE_FILE);
    if (!sequence_path || rat_write_file(sequence_path, text, strlen(text), 0644) != 0 ||
        rename_in_db(rat, SIG_FILE ".download", SIG_FILE) != 0 ||
        rename_in_db(rat, INDEX_FILE ".download", INDEX_FILE) != 0)
    {
        rat_fail(err, "cannot save the index: %s", strerror(errno));
        free(sequence_path);
        goto done;
    }
    free(sequence_path);
    result_out->old_sequence = old;
    result_out->sequence = fresh.sequence;
    result_out->count = fresh.count;
    snprintf(result_out->generated, sizeof(result_out->generated), "%s", fresh.generated);
    result = 0;

done:
    if (result != 0)
    {
        unlink_in_db(rat, INDEX_FILE ".download");
        unlink_in_db(rat, SIG_FILE ".download");
    }
    rat_index_free(&fresh);
    free(index_url);
    free(sig_url);
    free(index_new);
    free(sig_new);
    return result;
}

/** true if the file has the size and the SHA-256 of the index */
static bool matches_index(const char *path, const rat_remote_t *remote)
{
    uint8_t sha[32];
    uint64_t size;
    return rat_sha256_file(path, sha, &size) == 0 && size == remote->size &&
           memcmp(sha, remote->sha256, sizeof(sha)) == 0;
}

/**
 * download a package of the index into the cache and check it.
 * @param path_out gets the path of the file in the cache, to free.
 * @return 0, or -1 with nothing left in the cache.
 */
static int fetch_package(rat_t *rat, const rat_remote_t *remote, rat_progress_t progress,
                         void *context, char **path_out, rat_error_t *err)
{
    *path_out = NULL;
    char *cache = rat_path(rat, CACHE_DIR);
    if (!cache || rat_mkdirs(cache, 0755) != 0)
    {
        int e = errno;
        free(cache);
        return rat_fail(err, "cannot make the cache folder: %s", strerror(e));
    }
    size_t n = strlen(cache) + strlen(remote->file) + 16;
    char *path = malloc(n);
    char *part = malloc(n);
    char *url = repository_url(rat, err);
    char *file_url = url ? join_url(url, remote->file) : NULL;
    int result = -1;
    if (!path || !part || !file_url)
    {
        if (url)
        {
            rat_fail(err, "out of memory");
        }
        goto done;
    }
    snprintf(path, n, "%s/%s", cache, remote->file);
    snprintf(part, n, "%s/%s.part", cache, remote->file);

    // a file of an earlier download that stopped after its check is used
    if (matches_index(path, remote))
    {
        result = 0;
        goto done;
    }
    unlink(path);
    if (rat_download(file_url, part, remote->size, progress, context, err) != 0)
    {
        goto done;
    }
    if (!matches_index(part, remote))
    {
        unlink(part);
        rat_fail(err, "the download of %s is damaged: its size or SHA-256 is not the one in the "
                      "signed index",
                 remote->file);
        goto done;
    }
    if (rename(part, path) != 0)
    {
        rat_fail(err, "cannot save %s: %s", path, strerror(errno));
        unlink(part);
        goto done;
    }
    result = 0;

done:
    if (result == 0)
    {
        *path_out = path;
        path = NULL;
    }
    free(path);
    free(part);
    free(url);
    free(file_url);
    free(cache);
    return result;
}

int rat_fail_missing(const rat_index_t *index, const char *name, rat_error_t *err)
{
    const char *near[3];
    int found = rat_index_similar(index, name, near, 3);
    int n = snprintf(err->message, sizeof(err->message), "the repository has no package %s",
                     name);
    for (int i = 0; i < found && n > 0 && (size_t)n < sizeof(err->message); i++)
    {
        n += snprintf(err->message + n, sizeof(err->message) - (size_t)n, "%s%s",
                      i == 0 ? "; did you mean " : (i == found - 1 ? " or " : ", "), near[i]);
    }
    if (found > 0 && n > 0 && (size_t)n < sizeof(err->message))
    {
        snprintf(err->message + n, sizeof(err->message) - (size_t)n, "?");
    }
    return -1;
}

int rat_install_name(rat_t *rat, const char *name, unsigned flags, rat_note_t note,
                     rat_progress_t progress, void *context, rat_error_t *err)
{
    if (!rat->writable)
    {
        return rat_fail(err, "the root is open for queries only");
    }
    if (!rat_name_ok(name))
    {
        return rat_fail(err, "\"%s\" is not a package name", name);
    }
    rat_index_t index;
    if (rat_index_load(rat, &index, err) != 0)
    {
        return -1;
    }
    const rat_remote_t *remote = rat_index_find(&index, name);
    if (!remote)
    {
        rat_fail_missing(&index, name, err);
        rat_index_free(&index);
        return -1;
    }

    // the same version, or an older one without RAT_DOWNGRADE, is refused
    // before the download; rat_install_file checks again
    rat_info_t installed;
    rat_error_t ignored;
    if (rat_info(rat, name, &installed, &ignored) == 0)
    {
        int order = rat_version_compare(remote->info.version, remote->info.release,
                                        installed.version, installed.release);
        int result = 0;
        if (order == 0)
        {
            result = rat_fail(err, "%s %s-%ld is already installed", name, installed.version,
                              installed.release);
        }
        else if (order < 0 && !(flags & RAT_DOWNGRADE))
        {
            result = rat_fail(err, "%s %s-%ld is installed, which is newer than %s-%ld in the "
                                   "repository",
                              name, installed.version, installed.release, remote->info.version,
                              remote->info.release);
        }
        rat_info_free(&installed);
        if (result != 0)
        {
            rat_index_free(&index);
            return result;
        }
    }

    char *path;
    int result = fetch_package(rat, remote, progress, context, &path, err);
    if (result == 0)
    {
        result = rat_install_file(rat, path, flags, note, context, err);
        if (result == 0)
        {
            unlink(path);
        }
        free(path);
    }
    rat_index_free(&index);
    return result;
}

int rat_upgradable(rat_t *rat, const rat_index_t *index, rat_upgradable_t **items_out,
                   int *count_out, rat_error_t *err)
{
    *items_out = NULL;
    *count_out = 0;
    rat_info_t *infos;
    int count;
    if (rat_list(rat, &infos, &count, err) != 0)
    {
        return -1;
    }
    rat_upgradable_t *items = calloc((size_t)(count ? count : 1), sizeof(*items));
    if (!items)
    {
        rat_infos_free(infos, count);
        return rat_fail(err, "out of memory");
    }
    int found = 0;
    for (int i = 0; i < count; i++)
    {
        const rat_remote_t *remote = rat_index_find(index, infos[i].name);
        if (remote && rat_version_compare(remote->info.version, remote->info.release,
                                          infos[i].version, infos[i].release) > 0)
        {
            // the info moves into the list, so rat_infos_free must not free it
            items[found].installed = infos[i];
            items[found].remote = remote;
            memset(&infos[i], 0, sizeof(infos[i]));
            found++;
        }
    }
    rat_infos_free(infos, count);
    *items_out = items;
    *count_out = found;
    return 0;
}

void rat_upgradables_free(rat_upgradable_t *items, int count)
{
    for (int i = 0; items && i < count; i++)
    {
        rat_info_free(&items[i].installed);
    }
    free(items);
}

int rat_clean(rat_t *rat, uint64_t *freed_out, rat_error_t *err)
{
    *freed_out = 0;
    if (!rat->writable)
    {
        return rat_fail(err, "the root is open for queries only");
    }
    char *cache = rat_path(rat, CACHE_DIR);
    if (!cache)
    {
        return rat_fail(err, "out of memory");
    }
    DIR *dir = opendir(cache);
    if (dir)
    {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL)
        {
            if (entry->d_name[0] == '.')
            {
                continue;
            }
            size_t n = strlen(cache) + strlen(entry->d_name) + 2;
            char *path = malloc(n);
            struct stat st;
            if (path)
            {
                snprintf(path, n, "%s/%s", cache, entry->d_name);
                if (lstat(path, &st) == 0 && S_ISREG(st.st_mode))
                {
                    *freed_out += (uint64_t)st.st_size;
                }
            }
            free(path);
        }
        closedir(dir);
    }
    int result = 0;
    if (rat_remove_tree(cache) != 0)
    {
        result = rat_fail(err, "cannot empty the cache: %s", strerror(errno));
    }
    free(cache);
    return result;
}
