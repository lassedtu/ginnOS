/**
 * @file info.c
 * @brief librat: the fields of .RATINFO, and the rules for names and
 *        versions.
 */

#include "internal.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "conf.h"

bool rat_name_ok(const char *name)
{
    size_t length = strlen(name);
    if (length == 0 || length > RAT_NAME_MAX)
    {
        return false;
    }
    for (size_t i = 0; i < length; i++)
    {
        char c = name[i];
        bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (!alnum && (i == 0 || (c != '-' && c != '+' && c != '.')))
        {
            return false;
        }
    }
    return true;
}

bool rat_version_ok(const char *version)
{
    size_t length = strlen(version);
    if (length == 0 || length > RAT_VERSION_MAX)
    {
        return false;
    }
    for (size_t i = 0; i < length; i++)
    {
        char c = version[i];
        bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!alnum && c != '.' && c != '+' && c != '~' && c != '_')
        {
            return false;
        }
    }
    return true;
}

bool rat_text_ok(const char *text)
{
    size_t length = strlen(text);
    if (length > RAT_TEXT_MAX)
    {
        return false;
    }
    for (size_t i = 0; i < length; i++)
    {
        if ((unsigned char)text[i] < 0x20 || text[i] == 0x7f)
        {
            return false;
        }
    }
    return true;
}

int rat_parse_number(const char *text, uint64_t max, uint64_t *out)
{
    if (!text || *text == '\0')
    {
        return -1;
    }
    uint64_t value = 0;
    for (const char *p = text; *p; p++)
    {
        if (*p < '0' || *p > '9')
        {
            return -1;
        }
        uint64_t digit = (uint64_t)(*p - '0');
        if (value > (max - digit) / 10)
        {
            return -1;
        }
        value = value * 10 + digit;
    }
    *out = value;
    return 0;
}

/** a copy of text without the spaces at its start and end */
static void trimmed(const char *start, const char *end, char *out, size_t size)
{
    while (start < end && (*start == ' ' || *start == '\t'))
    {
        start++;
    }
    while (end > start && (end[-1] == ' ' || end[-1] == '\t'))
    {
        end--;
    }
    size_t n = (size_t)(end - start);
    if (n >= size)
    {
        n = size - 1; // too long: the checks of the caller refuse it
    }
    memcpy(out, start, n);
    out[n] = '\0';
}

/**
 * read one depend: "name" or "name (>= version)" or "name (>= version-release)".
 * @return 0, or -1 if it is not correct.
 */
static int parse_depend(const char *text, rat_depend_t *depend)
{
    memset(depend, 0, sizeof(*depend));
    char item[RAT_NAME_MAX + RAT_VERSION_MAX + 32];
    if (strlen(text) >= sizeof(item))
    {
        return -1;
    }
    trimmed(text, text + strlen(text), item, sizeof(item));
    char *open = strchr(item, '(');
    char name[RAT_NAME_MAX + 2];
    trimmed(item, open ? open : item + strlen(item), name, sizeof(name));
    if (!rat_name_ok(name))
    {
        return -1;
    }
    strcpy(depend->name, name);
    if (!open)
    {
        return 0;
    }

    char *close = strchr(open, ')');
    if (!close || close[1] != '\0')
    {
        return -1;
    }
    char limit[RAT_VERSION_MAX + 16];
    trimmed(open + 1, close, limit, sizeof(limit));
    if (strncmp(limit, ">=", 2) != 0)
    {
        return -1; // only ">=": no package needs more yet
    }
    char version[RAT_VERSION_MAX + 16];
    trimmed(limit + 2, limit + strlen(limit), version, sizeof(version));
    // a version has no '-', so the last one starts the release
    char *dash = strrchr(version, '-');
    if (dash)
    {
        uint64_t release;
        if (rat_parse_number(dash + 1, 1000000, &release) != 0 || release == 0)
        {
            return -1;
        }
        depend->release = (long)release;
        *dash = '\0';
    }
    if (!rat_version_ok(version))
    {
        return -1;
    }
    strcpy(depend->version, version);
    return 0;
}

/**
 * read the depends field into info.
 * @return 0, or -1 with the reason in err.
 */
static int parse_depends(const char *text, const char *where, rat_info_t *info,
                         rat_error_t *err)
{
    const char *p = text;
    while (*p == ' ' || *p == '\t')
    {
        p++;
    }
    if (*p == '\0')
    {
        return 0; // no depends
    }
    int count = 1;
    for (const char *c = text; *c; c++)
    {
        count += *c == ',';
    }
    if (count > RAT_DEPENDS_MAX)
    {
        return rat_fail(err, "%s: more than %d depends", where, RAT_DEPENDS_MAX);
    }
    info->depends = calloc((size_t)count, sizeof(*info->depends));
    if (!info->depends)
    {
        return rat_fail(err, "out of memory");
    }
    for (int i = 0; i < count; i++)
    {
        const char *comma = strchr(text, ',');
        size_t n = comma ? (size_t)(comma - text) : strlen(text);
        char item[RAT_NAME_MAX + RAT_VERSION_MAX + 32];
        bool fits = n < sizeof(item);
        if (fits)
        {
            memcpy(item, text, n);
            item[n] = '\0';
        }
        rat_depend_t *depend = &info->depends[info->depend_count];
        if (!fits || parse_depend(item, depend) != 0)
        {
            return rat_fail(err, "%s: the field \"depends\" is not correct: \"%.*s\"", where,
                            (int)(n < 64 ? n : 64), text);
        }
        if (strcmp(depend->name, info->name) == 0)
        {
            return rat_fail(err, "%s: the package needs itself", where);
        }
        for (int j = 0; j < info->depend_count; j++)
        {
            if (strcmp(info->depends[j].name, depend->name) == 0)
            {
                return rat_fail(err, "%s: the field \"depends\" has %s two times", where,
                                depend->name);
            }
        }
        info->depend_count++;
        text = comma ? comma + 1 : text + n;
    }
    return 0;
}

bool rat_depend_satisfied(const rat_depend_t *depend, const char *version, long release)
{
    if (depend->version[0] == '\0')
    {
        return true;
    }
    // a release of 0 is older than every real release (they start at 1)
    return rat_version_compare(version, release, depend->version, depend->release) >= 0;
}

void rat_depend_text(const rat_depend_t *depend, char *out, size_t size)
{
    if (depend->version[0] == '\0')
    {
        snprintf(out, size, "%s", depend->name);
    }
    else if (depend->release == 0)
    {
        snprintf(out, size, "%s (>= %s)", depend->name, depend->version);
    }
    else
    {
        snprintf(out, size, "%s (>= %s-%ld)", depend->name, depend->version, depend->release);
    }
}

/** where the fields are: a section of a file, and its name for messages */
typedef struct
{
    const conf_t *conf;
    const char *section;
    const char *where; // ".RATINFO", or "index.conf [lua]"
} fields_t;

/** copy a field that must be there and must pass check */
static int copy_field(const fields_t *f, const char *key, char *out, size_t size,
                      bool (*check)(const char *), rat_error_t *err)
{
    const char *value = conf_get(f->conf, f->section, key, NULL);
    if (!value || !check(value) || strlen(value) >= size)
    {
        return rat_fail(err, "%s: the field \"%s\" is %s", f->where, key,
                        value ? "not correct" : "missing");
    }
    strcpy(out, value);
    return 0;
}

static bool arch_ok(const char *arch)
{
    return strcmp(arch, "i686") == 0 || strcmp(arch, "x86_64") == 0 || strcmp(arch, "any") == 0;
}

int rat_info_from_conf(const conf_t *conf, const char *section, const char *where,
                       rat_info_t *info, rat_error_t *err)
{
    memset(info, 0, sizeof(*info));
    fields_t f = {conf, section, where};
    if (copy_field(&f, "name", info->name, sizeof(info->name), rat_name_ok, err) != 0 ||
        copy_field(&f, "version", info->version, sizeof(info->version), rat_version_ok, err) !=
            0 ||
        copy_field(&f, "arch", info->arch, sizeof(info->arch), arch_ok, err) != 0)
    {
        return -1;
    }

    uint64_t number;
    if (rat_parse_number(conf_get(conf, section, "release", NULL), 1000000, &number) != 0 ||
        number == 0)
    {
        return rat_fail(err, "%s: the field \"release\" is missing or not a positive number",
                        where);
    }
    info->release = (long)number;
    if (rat_parse_number(conf_get(conf, section, "installed_size", NULL), UINT64_MAX,
                         &info->installed_size) != 0)
    {
        return rat_fail(err, "%s: the field \"installed_size\" is missing or not a number",
                        where);
    }

    const char *description = conf_get(conf, section, "description", "");
    const char *licence = conf_get(conf, section, "licence", "");
    const char *installed = conf_get(conf, section, "installed", NULL);
    if (!rat_text_ok(description) || !rat_text_ok(licence) ||
        (installed && !rat_text_ok(installed)))
    {
        return rat_fail(err, "%s: a text field is too long or has a control character", where);
    }
    info->description = rat_strdup(description);
    info->licence = rat_strdup(licence);
    info->installed = installed ? rat_strdup(installed) : NULL;
    if (!info->description || !info->licence || (installed && !info->installed))
    {
        rat_info_free(info);
        return rat_fail(err, "out of memory");
    }
    if (parse_depends(conf_get(conf, section, "depends", ""), where, info, err) != 0)
    {
        rat_info_free(info);
        return -1;
    }
    // a record from before the field has no reason: the person asked for it
    const char *reason = conf_get(conf, section, "reason", "user");
    if (strcmp(reason, "user") != 0 && strcmp(reason, "depend") != 0)
    {
        rat_info_free(info);
        return rat_fail(err, "%s: the field \"reason\" is not user or depend", where);
    }
    info->as_depend = strcmp(reason, "depend") == 0;
    return 0;
}

int rat_parse_info(const char *text, rat_info_t *info, rat_error_t *err)
{
    memset(info, 0, sizeof(*info));
    conf_t *conf = conf_from_text(NULL, text);
    if (!conf)
    {
        return rat_fail(err, "out of memory");
    }
    int result = rat_info_from_conf(conf, "package", ".RATINFO", info, err);
    conf_free(conf);
    return result;
}

void rat_info_free(rat_info_t *info)
{
    free(info->description);
    free(info->licence);
    free(info->installed);
    free(info->depends);
    info->description = NULL;
    info->licence = NULL;
    info->installed = NULL;
    info->depends = NULL;
    info->depend_count = 0;
}

void rat_infos_free(rat_info_t *infos, int count)
{
    for (int i = 0; infos && i < count; i++)
    {
        rat_info_free(&infos[i]);
    }
    free(infos);
}
