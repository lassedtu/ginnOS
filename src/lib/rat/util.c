/**
 * @file util.c
 * @brief librat helpers: messages, paths, file data and SHA-256, safe
 *        writes, folders.
 */

#include "internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sha2.h"

int rat_fail(rat_error_t *err, const char *format, ...)
{
    if (err)
    {
        va_list args;
        va_start(args, format);
        vsnprintf(err->message, sizeof(err->message), format, args);
        va_end(args);
    }
    return -1;
}

void rat_say(rat_note_t note, void *context, const char *format, ...)
{
    if (!note)
    {
        return;
    }
    char text[RAT_ERROR_MAX];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    note(context, text);
}

char *rat_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy)
    {
        memcpy(copy, s, n);
    }
    return copy;
}

char *rat_path(const rat_t *rat, const char *rel)
{
    size_t n = strlen(rat->root) + strlen(rel) + 2;
    char *path = malloc(n);
    if (path)
    {
        snprintf(path, n, "%s/%s", rat->root, rel);
    }
    return path;
}

/** true for a byte that a path or a link target must not have */
static bool bad_byte(unsigned char c)
{
    return c < 0x20 || c == 0x7f;
}

const char *rat_check_path(const char *path, char out[RAT_PATH_MAX + 1])
{
    if (strncmp(path, "./", 2) == 0)
    {
        path += 2;
    }
    size_t length = strlen(path);
    if (length > 0 && path[length - 1] == '/')
    {
        length--;
    }
    if (length == 0)
    {
        return "the path is empty";
    }
    if (length > RAT_PATH_MAX)
    {
        return "the path is longer than 255 bytes";
    }
    if (path[0] == '/')
    {
        return "the path is absolute";
    }
    memcpy(out, path, length);
    out[length] = '\0';

    // each part: not empty, not "." or "..", no control characters
    const char *part = out;
    for (;;)
    {
        const char *end = strchr(part, '/');
        size_t n = end ? (size_t)(end - part) : strlen(part);
        if (n == 0)
        {
            return "the path has an empty part (\"//\")";
        }
        if ((n == 1 && part[0] == '.') || (n == 2 && part[0] == '.' && part[1] == '.'))
        {
            return "the path has a \".\" or \"..\" part";
        }
        for (size_t i = 0; i < n; i++)
        {
            if (bad_byte((unsigned char)part[i]))
            {
                return "the path has a control character";
            }
        }
        if (!end)
        {
            break;
        }
        part = end + 1;
    }
    return NULL;
}

const char *rat_check_link(const char *path, const char *target)
{
    size_t length = strlen(target);
    if (length == 0)
    {
        return "the link target is empty";
    }
    if (length > 100)
    {
        return "the link target is longer than 100 bytes";
    }
    if (target[0] == '/')
    {
        return "the link target is absolute";
    }
    for (size_t i = 0; i < length; i++)
    {
        if (bad_byte((unsigned char)target[i]))
        {
            return "the link target has a control character";
        }
    }

    // the depth of the link's folder, then follow the target's parts
    int depth = 0;
    for (const char *p = path; *p; p++)
    {
        depth += *p == '/';
    }
    const char *part = target;
    while (*part)
    {
        const char *end = strchr(part, '/');
        size_t n = end ? (size_t)(end - part) : strlen(part);
        if (n == 2 && part[0] == '.' && part[1] == '.')
        {
            if (--depth < 0)
            {
                return "the link target is outside the package";
            }
        }
        else if (n > 0 && !(n == 1 && part[0] == '.'))
        {
            depth++;
        }
        if (!end)
        {
            break;
        }
        part = end + 1;
    }
    return NULL;
}

void rat_hex(const uint8_t sha[32], char out[65])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; i++)
    {
        out[2 * i] = digits[sha[i] >> 4];
        out[2 * i + 1] = digits[sha[i] & 0xf];
    }
    out[64] = '\0';
}

/** the value of a hexadecimal digit, or -1 */
static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    return -1;
}

int rat_unhex(const char *text, uint8_t sha[32])
{
    for (size_t i = 0; i < 32; i++)
    {
        int high = hex_value(text[2 * i]);
        int low = high < 0 ? -1 : hex_value(text[2 * i + 1]);
        if (low < 0)
        {
            return -1;
        }
        sha[i] = (uint8_t)(high << 4 | low);
    }
    return text[64] == '\0' ? 0 : -1;
}

int rat_sha256_file(const char *path, uint8_t sha[32], uint64_t *size_out)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        return -1;
    }
    SHA2_CTX ctx;
    SHA256Init(&ctx);
    uint64_t size = 0;
    uint8_t buffer[8192]; // on the stack, so two threads can hash at one time
    for (;;)
    {
        ssize_t n = read(fd, buffer, sizeof(buffer));
        if (n < 0)
        {
            int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        if (n == 0)
        {
            break;
        }
        SHA256Update(&ctx, buffer, (size_t)n);
        size += (uint64_t)n;
    }
    close(fd);
    SHA256Final(sha, &ctx);
    if (size_out)
    {
        *size_out = size;
    }
    return 0;
}

char *rat_read_file(const char *path, size_t max, size_t *size_out)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        return NULL;
    }
    size_t capacity = 4096;
    size_t size = 0;
    char *data = malloc(capacity + 1);
    while (data)
    {
        if (size == capacity)
        {
            if (capacity >= max)
            {
                free(data);
                close(fd);
                errno = EFBIG;
                return NULL;
            }
            capacity = capacity * 2 > max ? max : capacity * 2;
            char *bigger = realloc(data, capacity + 1);
            if (!bigger)
            {
                free(data);
                data = NULL;
                break;
            }
            data = bigger;
        }
        ssize_t n = read(fd, data + size, capacity - size);
        if (n < 0)
        {
            int saved = errno;
            free(data);
            close(fd);
            errno = saved;
            return NULL;
        }
        if (n == 0)
        {
            break;
        }
        size += (size_t)n;
    }
    close(fd);
    if (!data)
    {
        errno = ENOMEM;
        return NULL;
    }
    data[size] = '\0';
    if (size_out)
    {
        *size_out = size;
    }
    return data;
}

/** write all of data to fd. @return 0, or -1 with errno set */
static int write_all(int fd, const void *data, size_t size)
{
    const char *p = data;
    while (size > 0)
    {
        ssize_t n = write(fd, p, size);
        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return -1;
        }
        p += n;
        size -= (size_t)n;
    }
    return 0;
}

int rat_write_file(const char *path, const void *data, size_t size, uint32_t mode)
{
    size_t n = strlen(path) + 5;
    char *temp = malloc(n);
    if (!temp)
    {
        errno = ENOMEM;
        return -1;
    }
    snprintf(temp, n, "%s.new", path);
    int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)mode);
    if (fd < 0)
    {
        int saved = errno;
        free(temp);
        errno = saved;
        return -1;
    }
    int result = 0;
    if (write_all(fd, data, size) != 0 || fchmod(fd, (mode_t)mode) != 0 || fsync(fd) != 0)
    {
        result = -1;
    }
    int saved = errno;
    if (close(fd) != 0 && result == 0)
    {
        result = -1;
        saved = errno;
    }
    if (result == 0 && rename(temp, path) != 0)
    {
        result = -1;
        saved = errno;
    }
    if (result != 0)
    {
        unlink(temp);
    }
    free(temp);
    errno = saved;
    return result;
}

int rat_mkdirs(const char *path, uint32_t mode)
{
    char *copy = rat_strdup(path);
    if (!copy)
    {
        errno = ENOMEM;
        return -1;
    }
    for (char *p = copy + 1;; p++)
    {
        if (*p != '/' && *p != '\0')
        {
            continue;
        }
        char saved = *p;
        *p = '\0';
        if (mkdir(copy, (mode_t)mode) != 0 && errno != EEXIST)
        {
            int e = errno;
            free(copy);
            errno = e;
            return -1;
        }
        *p = saved;
        if (saved == '\0')
        {
            break;
        }
    }
    free(copy);
    return 0;
}

int rat_remove_tree(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0)
    {
        return errno == ENOENT ? 0 : -1;
    }
    if (!S_ISDIR(st.st_mode))
    {
        return unlink(path) == 0 || errno == ENOENT ? 0 : -1;
    }
    DIR *dir = opendir(path);
    if (!dir)
    {
        return -1;
    }
    int result = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL)
    {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
        {
            continue;
        }
        size_t n = strlen(path) + strlen(entry->d_name) + 2;
        char *child = malloc(n);
        if (!child)
        {
            errno = ENOMEM;
            result = -1;
            break;
        }
        snprintf(child, n, "%s/%s", path, entry->d_name);
        if (rat_remove_tree(child) != 0)
        {
            result = -1;
        }
        free(child);
    }
    closedir(dir);
    if (result == 0 && rmdir(path) != 0 && errno != ENOENT)
    {
        result = -1;
    }
    return result;
}

void rat_entry_clear(rat_entry_t *entry)
{
    free(entry->path);
    free(entry->target);
    entry->path = NULL;
    entry->target = NULL;
}

void rat_entries_free(rat_entry_t *entries, int count)
{
    for (int i = 0; entries && i < count; i++)
    {
        rat_entry_clear(&entries[i]);
    }
    free(entries);
}

int rat_compare_entries(const void *a, const void *b)
{
    return strcmp(((const rat_entry_t *)a)->path, ((const rat_entry_t *)b)->path);
}

void rat_sort_entries(rat_entry_t *entries, int count)
{
    if (count > 1)
    {
        qsort(entries, (size_t)count, sizeof(*entries), rat_compare_entries);
    }
}

bool rat_is_settings(const rat_entry_t *entry)
{
    return entry->type == RAT_ENTRY_FILE && strncmp(entry->path, "etc/", 4) == 0;
}
