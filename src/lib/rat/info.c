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

/** the longest description and licence */
#define TEXT_FIELD_MAX 512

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

/** a version: 1 to RAT_VERSION_MAX characters of 0-9 a-z A-Z . + ~ _ */
static bool version_ok(const char *version)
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

/** true for a text field without control characters, and not too long */
static bool text_ok(const char *text)
{
    size_t length = strlen(text);
    if (length > TEXT_FIELD_MAX)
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

/** a whole number of decimal digits only. @return 0, or -1 */
static int parse_number(const char *text, uint64_t max, uint64_t *out)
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

/** copy a field that must be there and must pass check */
static int copy_field(const conf_t *conf, const char *key, char *out, size_t size,
                      bool (*check)(const char *), rat_error_t *err)
{
    const char *value = conf_get(conf, "package", key, NULL);
    if (!value || !check(value) || strlen(value) >= size)
    {
        return rat_fail(err, ".RATINFO: the field \"%s\" is %s", key,
                        value ? "not correct" : "missing");
    }
    strcpy(out, value);
    return 0;
}

static bool arch_ok(const char *arch)
{
    return strcmp(arch, "i686") == 0 || strcmp(arch, "x86_64") == 0 || strcmp(arch, "any") == 0;
}

int rat_parse_info(const char *text, rat_info_t *info, rat_error_t *err)
{
    memset(info, 0, sizeof(*info));
    conf_t *conf = conf_from_text(NULL, text);
    if (!conf)
    {
        return rat_fail(err, "out of memory");
    }
    int result = -1;
    if (copy_field(conf, "name", info->name, sizeof(info->name), rat_name_ok, err) != 0 ||
        copy_field(conf, "version", info->version, sizeof(info->version), version_ok, err) != 0 ||
        copy_field(conf, "arch", info->arch, sizeof(info->arch), arch_ok, err) != 0)
    {
        goto done;
    }

    uint64_t number;
    if (parse_number(conf_get(conf, "package", "release", NULL), 1000000, &number) != 0 ||
        number == 0)
    {
        rat_fail(err, ".RATINFO: the field \"release\" is missing or not a positive number");
        goto done;
    }
    info->release = (long)number;
    if (parse_number(conf_get(conf, "package", "installed_size", NULL), UINT64_MAX,
                     &info->installed_size) != 0)
    {
        rat_fail(err, ".RATINFO: the field \"installed_size\" is missing or not a number");
        goto done;
    }

    const char *description = conf_get(conf, "package", "description", "");
    const char *licence = conf_get(conf, "package", "licence", "");
    const char *installed = conf_get(conf, "package", "installed", NULL);
    if (!text_ok(description) || !text_ok(licence) || (installed && !text_ok(installed)))
    {
        rat_fail(err, ".RATINFO: a text field is too long or has a control character");
        goto done;
    }
    info->description = rat_strdup(description);
    info->licence = rat_strdup(licence);
    info->installed = installed ? rat_strdup(installed) : NULL;
    if (!info->description || !info->licence || (installed && !info->installed))
    {
        rat_info_free(info);
        rat_fail(err, "out of memory");
        goto done;
    }
    result = 0;

done:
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
