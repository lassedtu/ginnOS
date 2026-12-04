/**
 * @file archive.c
 * @brief librat: read and check a package file (gzip, then ustar), and
 *        unpack its files and links into a stage folder.
 *
 * the reader takes only what mkpkg makes: POSIX ustar headers (magic
 * "ustar", version "00"), with regular files, folders and symbolic links.
 * it refuses GNU and pax extensions, hard links, devices and named pipes.
 */

#include "internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "sha2.h"

#define BLOCK 512

/** the paths that a package must not have, with everything below them */
static const char *const reserved[] = {RAT_DB_DIR, "dev", "proc", "tmp"};

/** the state of one read */
typedef struct
{
    gzFile gz;
    const char *file;  // the package file, for messages
    const char *stage; // the stage folder, or NULL to only check
    rat_error_t *err;
    int headers;       // the headers read so far
} reader_t;

/**
 * the last zlib error, without the "<file>: " that zlib puts before it,
 * because the messages of librat give the file already.
 */
static const char *gz_reason(const reader_t *r, int *code)
{
    const char *why = gzerror(r->gz, code);
    size_t n = strlen(r->file);
    if (strncmp(why, r->file, n) == 0 && why[n] == ':' && why[n + 1] == ' ')
    {
        why += n + 2;
    }
    return why;
}

/** read one block. @return 1, 0 at the end of the data, or -1 (err set) */
static int read_block(reader_t *r, uint8_t block[BLOCK])
{
    int n = gzread(r->gz, block, BLOCK);
    if (n == BLOCK)
    {
        return 1;
    }
    if (n == 0 && gzeof(r->gz))
    {
        return 0;
    }
    int code;
    const char *why = gz_reason(r, &code);
    if (n >= 0 && code == Z_OK)
    {
        why = "the archive ends in the middle of a block";
    }
    return rat_fail(r->err, "%s: %s", r->file, why);
}

/** an octal number field. @return 0, or -1 */
static int octal(const uint8_t *field, size_t size, uint64_t *out)
{
    size_t i = 0;
    while (i < size && field[i] == ' ')
    {
        i++;
    }
    uint64_t value = 0;
    size_t digits = 0;
    for (; i < size && field[i] >= '0' && field[i] <= '7'; i++, digits++)
    {
        if (value > (UINT64_MAX >> 3))
        {
            return -1;
        }
        value = value << 3 | (uint64_t)(field[i] - '0');
    }
    for (; i < size; i++)
    {
        if (field[i] != ' ' && field[i] != '\0')
        {
            return -1;
        }
    }
    *out = value;
    return digits > 0 ? 0 : -1;
}

/** copy a text field that may have no '\0' at its end */
static void text_field(const uint8_t *field, size_t size, char *out)
{
    size_t n = 0;
    while (n < size && field[n] != '\0')
    {
        n++;
    }
    memcpy(out, field, n);
    out[n] = '\0';
}

static bool all_zero(const uint8_t block[BLOCK])
{
    for (int i = 0; i < BLOCK; i++)
    {
        if (block[i] != 0)
        {
            return false;
        }
    }
    return true;
}

/** check the header checksum: the sum of all bytes, the field as spaces */
static bool checksum_ok(const uint8_t block[BLOCK])
{
    uint64_t stored;
    if (octal(block + 148, 8, &stored) != 0)
    {
        return false;
    }
    uint64_t sum = 0;
    for (int i = 0; i < BLOCK; i++)
    {
        sum += (i >= 148 && i < 156) ? ' ' : block[i];
    }
    return sum == stored;
}

static bool is_reserved(const char *path)
{
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++)
    {
        size_t n = strlen(reserved[i]);
        if (strncmp(path, reserved[i], n) == 0 && (path[n] == '\0' || path[n] == '/'))
        {
            return true;
        }
    }
    return false;
}

/** a header that was read and checked */
typedef struct
{
    char path[RAT_PATH_MAX + 1];
    char type;
    uint32_t mode;
    uint64_t size;
    char target[101];
} header_t;

/**
 * read the next header.
 * @return 1, 0 at the end of the archive, or -1.
 */
static int read_header(reader_t *r, header_t *h)
{
    uint8_t block[BLOCK];
    int got = read_block(r, block);
    if (got <= 0)
    {
        if (got < 0)
        {
            return -1;
        }
        return rat_fail(r->err, "%s: %s", r->file,
                        r->headers ? "the archive has no end blocks" : "the archive is empty");
    }
    r->headers++;
    if (all_zero(block))
    {
        // the end: a second zero block, and nothing but zeros after it
        got = read_block(r, block);
        if (got < 0)
        {
            return -1;
        }
        while (got > 0)
        {
            if (!all_zero(block))
            {
                return rat_fail(r->err, "%s: data after the end of the archive", r->file);
            }
            got = read_block(r, block);
            if (got < 0)
            {
                return -1;
            }
        }
        return 0;
    }

    if (!checksum_ok(block))
    {
        return rat_fail(r->err, "%s: a member header has a bad checksum", r->file);
    }
    if (memcmp(block + 257, "ustar", 6) != 0 || memcmp(block + 263, "00", 2) != 0)
    {
        return rat_fail(r->err, "%s: a member header is not POSIX ustar", r->file);
    }

    char name[101];
    char prefix[156];
    char raw[257];
    text_field(block, 100, name);
    text_field(block + 345, 155, prefix);
    snprintf(raw, sizeof(raw), "%s%s%s", prefix, prefix[0] ? "/" : "", name);
    const char *why = rat_check_path(raw, h->path);
    if (why)
    {
        return rat_fail(r->err, "%s: member \"%s\": %s", r->file, raw, why);
    }

    uint64_t mode;
    if (octal(block + 100, 8, &mode) != 0 || octal(block + 124, 12, &h->size) != 0)
    {
        return rat_fail(r->err, "%s: member \"%s\": a bad mode or size field", r->file, h->path);
    }
    if (mode & ~(uint64_t)0777)
    {
        return rat_fail(r->err, "%s: member \"%s\": a setuid, setgid or sticky bit", r->file,
                        h->path);
    }
    h->mode = (uint32_t)mode;

    char flag = (char)block[156];
    h->target[0] = '\0';
    if (flag == '0' || flag == '\0')
    {
        h->type = RAT_ENTRY_FILE;
    }
    else if (flag == '5')
    {
        h->type = RAT_ENTRY_DIR;
    }
    else if (flag == '2')
    {
        h->type = RAT_ENTRY_LINK;
        text_field(block + 157, 100, h->target);
        why = rat_check_link(h->path, h->target);
        if (why)
        {
            return rat_fail(r->err, "%s: member \"%s\": %s", r->file, h->path, why);
        }
    }
    else
    {
        return rat_fail(r->err,
                        "%s: member \"%s\": type '%c' is not allowed (only files, folders "
                        "and symbolic links)",
                        r->file, h->path, flag);
    }
    if (h->type != RAT_ENTRY_FILE && h->size != 0)
    {
        return rat_fail(r->err, "%s: member \"%s\": a folder or link with data", r->file,
                        h->path);
    }
    return 1;
}

/**
 * read the data of a file member: hash it, and write it to fd when fd is
 * not -1. then skip the padding to the next block.
 * @param keep when not NULL, the data is also copied there (size + 1 bytes).
 * @return 0, or -1.
 */
static int read_data(reader_t *r, const header_t *h, int fd, uint8_t sha[32], char *keep)
{
    SHA2_CTX ctx;
    SHA256Init(&ctx);
    uint64_t left = h->size;
    uint64_t done = 0;
    uint8_t buffer[8192];
    while (left > 0)
    {
        unsigned want = left < sizeof(buffer) ? (unsigned)left : (unsigned)sizeof(buffer);
        int n = gzread(r->gz, buffer, want);
        if (n <= 0)
        {
            int code;
            const char *why = gz_reason(r, &code);
            return rat_fail(r->err, "%s: member \"%s\": %s", r->file, h->path,
                            code == Z_OK ? "the archive ends in the middle of the data" : why);
        }
        SHA256Update(&ctx, buffer, (size_t)n);
        if (keep)
        {
            memcpy(keep + done, buffer, (size_t)n);
        }
        for (int at = 0; fd >= 0 && at < n;)
        {
            ssize_t w = write(fd, buffer + at, (size_t)(n - at));
            if (w < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                return rat_fail(r->err, "cannot write the file \"%s\" to the stage folder: %s",
                                h->path, strerror(errno));
            }
            at += (int)w;
        }
        left -= (uint64_t)n;
        done += (uint64_t)n;
    }
    SHA256Final(sha, &ctx);

    unsigned padding = (unsigned)((BLOCK - h->size % BLOCK) % BLOCK);
    if (padding > 0 && gzread(r->gz, buffer, padding) != (int)padding)
    {
        return rat_fail(r->err, "%s: the archive ends in the middle of a block", r->file);
    }
    return 0;
}

/** the path of a member in the stage folder, or NULL (no memory) */
static char *stage_path(const reader_t *r, const char *path)
{
    char name[RAT_STAGE_NAME_MAX];
    rat_stage_name(path, name);
    size_t n = strlen(r->stage) + strlen(name) + 2;
    char *full = malloc(n);
    if (full)
    {
        snprintf(full, n, "%s/%s", r->stage, name);
    }
    return full;
}

/** read a file member, into the stage folder when there is one */
static int read_file_member(reader_t *r, const header_t *h, rat_entry_t *entry)
{
    int fd = -1;
    char *path = NULL;
    if (r->stage)
    {
        path = stage_path(r, h->path);
        if (!path)
        {
            return rat_fail(r->err, "out of memory");
        }
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0)
        {
            rat_fail(r->err, "cannot make \"%s\": %s", path, strerror(errno));
            free(path);
            return -1;
        }
    }
    int result = read_data(r, h, fd, entry->sha256, NULL);
    if (fd >= 0)
    {
        if (result == 0 && (fchmod(fd, (mode_t)h->mode) != 0 || fsync(fd) != 0))
        {
            result = rat_fail(r->err, "cannot write \"%s\": %s", path, strerror(errno));
        }
        close(fd);
    }
    free(path);
    return result;
}

/** make a link member in the stage folder */
static int stage_link(reader_t *r, const header_t *h)
{
    char *path = stage_path(r, h->path);
    if (!path)
    {
        return rat_fail(r->err, "out of memory");
    }
    int result = 0;
    if (symlink(h->target, path) != 0)
    {
        result = rat_fail(r->err, "cannot make the link \"%s\": %s", path, strerror(errno));
    }
    free(path);
    return result;
}

/** read .RATINFO, which must be the first member */
static int read_ratinfo(reader_t *r, const char *arch, rat_package_t *package)
{
    header_t h;
    int got = read_header(r, &h);
    if (got <= 0)
    {
        // an archive of only end blocks
        return got < 0 ? -1 : rat_fail(r->err, "%s: the archive is empty", r->file);
    }
    if (strcmp(h.path, ".RATINFO") != 0 || h.type != RAT_ENTRY_FILE)
    {
        return rat_fail(r->err, "%s: the first member is not .RATINFO", r->file);
    }
    if (h.size > RAT_RATINFO_MAX)
    {
        return rat_fail(r->err, "%s: .RATINFO is larger than 64 KiB", r->file);
    }
    package->ratinfo = malloc((size_t)h.size + 1);
    if (!package->ratinfo)
    {
        return rat_fail(r->err, "out of memory");
    }
    uint8_t sha[32];
    if (read_data(r, &h, -1, sha, package->ratinfo) != 0)
    {
        return -1;
    }
    package->ratinfo[h.size] = '\0';
    if (strlen(package->ratinfo) != h.size)
    {
        return rat_fail(r->err, "%s: .RATINFO has a zero byte", r->file);
    }
    if (rat_parse_info(package->ratinfo, &package->info, r->err) != 0)
    {
        return -1;
    }
    if (package->info.installed)
    {
        return rat_fail(r->err, "%s: .RATINFO has the field \"installed\"", r->file);
    }
    // the reason belongs to the record of an install, as "installed" does
    conf_t *conf = conf_from_text(NULL, package->ratinfo);
    bool has_reason = !conf || conf_get(conf, "package", "reason", NULL) != NULL;
    conf_free(conf);
    if (has_reason)
    {
        return rat_fail(r->err, "%s: .RATINFO has the field \"reason\"", r->file);
    }
    if (arch && strcmp(package->info.arch, "any") != 0 && strcmp(package->info.arch, arch) != 0)
    {
        return rat_fail(r->err, "%s: the package is for %s, not for %s", r->file,
                        package->info.arch, arch);
    }
    return 0;
}

/** add a member to the package. @return 0, or -1 */
static int add_entry(reader_t *r, rat_package_t *package, int *capacity, const header_t *h,
                     rat_entry_t **entry_out)
{
    if (package->count >= RAT_ENTRIES_MAX)
    {
        return rat_fail(r->err, "%s: more than %d members", r->file, RAT_ENTRIES_MAX);
    }
    if (package->count == *capacity)
    {
        int bigger = *capacity ? *capacity * 2 : 64;
        rat_entry_t *grown = realloc(package->entries, (size_t)bigger * sizeof(*grown));
        if (!grown)
        {
            return rat_fail(r->err, "out of memory");
        }
        package->entries = grown;
        *capacity = bigger;
    }
    rat_entry_t *entry = &package->entries[package->count];
    memset(entry, 0, sizeof(*entry));
    entry->path = rat_strdup(h->path);
    entry->target = h->type == RAT_ENTRY_LINK ? rat_strdup(h->target) : NULL;
    if (!entry->path || (h->type == RAT_ENTRY_LINK && !entry->target))
    {
        rat_entry_clear(entry);
        return rat_fail(r->err, "out of memory");
    }
    entry->type = h->type;
    entry->mode = h->mode;
    entry->size = h->size;
    package->count++;
    *entry_out = entry;
    return 0;
}

/**
 * the rules over the whole package: no path two times, and the folder of
 * each path is a folder of the package (so no path goes through a file
 * or a link).
 */
static int check_tree(reader_t *r, rat_package_t *package)
{
    rat_sort_entries(package->entries, package->count);
    for (int i = 1; i < package->count; i++)
    {
        if (strcmp(package->entries[i - 1].path, package->entries[i].path) == 0)
        {
            return rat_fail(r->err, "%s: \"%s\" is in the archive two times", r->file,
                            package->entries[i].path);
        }
    }
    for (int i = 0; i < package->count; i++)
    {
        const char *path = package->entries[i].path;
        const char *slash = strrchr(path, '/');
        if (!slash)
        {
            continue;
        }
        char parent[RAT_PATH_MAX + 1];
        memcpy(parent, path, (size_t)(slash - path));
        parent[slash - path] = '\0';
        rat_entry_t key = {.path = parent};
        const rat_entry_t *found = bsearch(&key, package->entries, (size_t)package->count,
                                           sizeof(key), rat_compare_entries);
        if (!found || found->type != RAT_ENTRY_DIR)
        {
            return rat_fail(r->err, "%s: the folder of \"%s\" is %s", r->file, path,
                            found ? "not a folder in the package" : "not in the package");
        }
    }
    return 0;
}

int rat_package_unpack(const char *path, const char *arch, const char *stage,
                       rat_package_t *package, rat_error_t *err)
{
    memset(package, 0, sizeof(*package));
    reader_t r = {.file = path, .stage = stage, .err = err};
    r.gz = gzopen(path, "rb");
    if (!r.gz)
    {
        return rat_fail(err, "%s: %s", path, errno ? strerror(errno) : "cannot open");
    }
    int capacity = 0;
    int result = -1;
    if (gzdirect(r.gz))
    {
        rat_fail(err, "%s: not a package (the data is not gzip)", path);
        goto done;
    }
    if (read_ratinfo(&r, arch, package) != 0)
    {
        goto done;
    }

    uint64_t total = 0;
    for (;;)
    {
        header_t h;
        int got = read_header(&r, &h);
        if (got < 0)
        {
            goto done;
        }
        if (got == 0)
        {
            break;
        }
        if (strcmp(h.path, ".RATINFO") == 0 || is_reserved(h.path))
        {
            rat_fail(err, "%s: member \"%s\": the path is not allowed in a package", path,
                     h.path);
            goto done;
        }
        rat_entry_t *entry = NULL;
        if (add_entry(&r, package, &capacity, &h, &entry) != 0)
        {
            goto done;
        }
        if (h.type == RAT_ENTRY_FILE)
        {
            total += h.size;
            if (total > package->info.installed_size)
            {
                rat_fail(err, "%s: the files are larger than installed_size", path);
                goto done;
            }
            if (read_file_member(&r, &h, entry) != 0)
            {
                goto done;
            }
        }
        else if (h.type == RAT_ENTRY_LINK && stage && stage_link(&r, &h) != 0)
        {
            goto done;
        }
    }
    result = check_tree(&r, package);

done:
    gzclose(r.gz);
    if (result != 0)
    {
        rat_package_free(package);
    }
    return result;
}

int rat_package_read(const char *path, const char *arch, rat_package_t *package,
                     rat_error_t *err)
{
    return rat_package_unpack(path, arch, NULL, package, err);
}

void rat_package_free(rat_package_t *package)
{
    rat_info_free(&package->info);
    rat_entries_free(package->entries, package->count);
    free(package->ratinfo);
    memset(package, 0, sizeof(*package));
}

void rat_stage_name(const char *path, char out[RAT_STAGE_NAME_MAX])
{
    uint8_t sha[32];
    SHA2_CTX ctx;
    SHA256Init(&ctx);
    SHA256Update(&ctx, path, strlen(path));
    SHA256Final(sha, &ctx);
    out[0] = 'f';
    rat_hex(sha, out + 1);
}
