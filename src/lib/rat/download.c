/**
 * @file download.c
 * @brief librat: download a file with libcurl.
 *
 * only https and file URLs are used (file is for tests and for a
 * repository on a disk). a redirect must go to https too, as GitHub
 * sends the release assets from another host.
 */

#include "internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <curl/curl.h>

/** the state of one download */
typedef struct
{
    FILE *file;
    uint64_t written;
    uint64_t max_size;
    bool too_large;
    const char *name; // the last part of the URL, for the progress
    rat_progress_t progress;
    void *context;
} transfer_t;

static size_t write_data(char *data, size_t size, size_t count, void *user)
{
    transfer_t *t = user;
    size_t n = size * count;
    if (t->written + n > t->max_size)
    {
        t->too_large = true;
        return 0; // libcurl stops with CURLE_WRITE_ERROR
    }
    if (fwrite(data, 1, n, t->file) != n)
    {
        return 0;
    }
    t->written += n;
    return n;
}

static int show_progress(void *user, curl_off_t total, curl_off_t done, curl_off_t up_total,
                         curl_off_t up_done)
{
    (void)up_total;
    (void)up_done;
    transfer_t *t = user;
    if (t->progress)
    {
        t->progress(t->context, t->name, done > 0 ? (uint64_t)done : 0,
                    total > 0 ? (uint64_t)total : 0);
    }
    return 0;
}

/** the last part of a URL */
static const char *last_part(const char *url)
{
    const char *slash = strrchr(url, '/');
    return slash ? slash + 1 : url;
}

int rat_download(const char *url, const char *path, uint64_t max_size, rat_progress_t progress,
                 void *context, rat_error_t *err)
{
    static bool started;
    if (!started)
    {
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        {
            return rat_fail(err, "cannot start libcurl");
        }
        started = true;
    }

    FILE *file = fopen(path, "wb");
    if (!file)
    {
        return rat_fail(err, "cannot write %s: %s", path, strerror(errno));
    }
    CURL *curl = curl_easy_init();
    if (!curl)
    {
        fclose(file);
        unlink(path);
        return rat_fail(err, "out of memory");
    }

    transfer_t t = {file, 0, max_size, false, last_part(url), progress, context};
    char reason[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https,file");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
    // a connection that sends nothing for a minute is given up
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "rat/1");
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, reason);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_data);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &t);
    if (progress)
    {
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, show_progress);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &t);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    }

    CURLcode code = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    bool closed = fclose(file) == 0;

    int result = 0;
    if (t.too_large)
    {
        result = rat_fail(err, "%s: the file is larger than %llu bytes", url,
                          (unsigned long long)max_size);
    }
    else if (code != CURLE_OK)
    {
        result = rat_fail(err, "cannot download %s: %s", url,
                          reason[0] ? reason : curl_easy_strerror(code));
    }
    else if (!closed)
    {
        result = rat_fail(err, "cannot write %s: %s", path, strerror(errno));
    }
    if (result != 0)
    {
        unlink(path);
    }
    return result;
}
