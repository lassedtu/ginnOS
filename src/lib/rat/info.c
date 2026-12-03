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
    info->description = NULL;
    info->licence = NULL;
    info->installed = NULL;
}

void rat_infos_free(rat_info_t *infos, int count)
{
    for (int i = 0; infos && i < count; i++)
    {
        rat_info_free(&infos[i]);
    }
    free(infos);
}
