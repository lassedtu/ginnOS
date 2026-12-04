/**
 * @file depends.c
 * @brief librat: packages that need other packages. the order of the
 *        installs for a list of names, and the checks of an install.
 *
 * the resolver walks the depends of the index depth first and puts each
 * package after the packages that it needs. an installed package that
 * is good enough for a depend stays as it is, and rat does not walk its
 * depends: the install of that package checked them. two packages that
 * need each other (directly or through others) are refused, because
 * neither of them can go first.
 */

#include "internal.h"

#include <stdlib.h>
#include <string.h>

/** the state of a package of the index in the walk */
typedef enum
{
    WALK_NEW,  // not seen yet
    WALK_OPEN, // its depends are being walked
    WALK_DONE, // it has a step, or the installed version is good enough
} walk_t;

/** the work of one rat_resolve */
typedef struct
{
    rat_t *rat;
    const rat_index_t *index;
    walk_t *states;      // one for each package of the index
    int *step_of;        // the step of each package of the index, or -1
    rat_step_t *steps;
    int count;
    const char **path;   // the packages that are open, the first at 0
    int depth;
    rat_error_t *err;
} resolver_t;

/** the place of a package in the index */
static int index_place(const rat_index_t *index, const rat_remote_t *remote)
{
    return (int)(remote - index->packages);
}

/** the message for a circle: "a needs b, which needs a" */
static int fail_circle(resolver_t *r, const char *name)
{
    int start = 0;
    while (start < r->depth && strcmp(r->path[start], name) != 0)
    {
        start++;
    }
    int n = snprintf(r->err->message, sizeof(r->err->message),
                     "the packages need each other in a circle: ");
    for (int i = start; i < r->depth && n > 0 && (size_t)n < sizeof(r->err->message); i++)
    {
        n += snprintf(r->err->message + n, sizeof(r->err->message) - (size_t)n, "%s needs ",
                      r->path[i]);
    }
    if (n > 0 && (size_t)n < sizeof(r->err->message))
    {
        snprintf(r->err->message + n, sizeof(r->err->message) - (size_t)n, "%s", name);
    }
    return -1;
}

static int walk(resolver_t *r, const rat_remote_t *remote, bool as_depend);

/**
 * make sure that a depend of a package is good after the steps.
 * @param who the package that needs it.
 */
static int walk_depend(resolver_t *r, const char *who, const rat_depend_t *depend)
{
    char text[RAT_NAME_MAX + RAT_VERSION_MAX + 32];
    rat_depend_text(depend, text, sizeof(text));
    const rat_remote_t *remote = rat_index_find(r->index, depend->name);
    int place = remote ? index_place(r->index, remote) : -1;
    if (place >= 0 && r->states[place] == WALK_OPEN)
    {
        return fail_circle(r, depend->name);
    }
    if (place >= 0 && r->step_of[place] >= 0)
    {
        // a step installs the version of the index
        if (!rat_depend_satisfied(depend, remote->info.version, remote->info.release))
        {
            return rat_fail(r->err, "%s needs %s, and the repository has %s-%ld", who, text,
                            remote->info.version, remote->info.release);
        }
        return 0;
    }

    rat_info_t installed;
    rat_error_t ignored;
    bool is_installed = rat_info(r->rat, depend->name, &installed, &ignored) == 0;
    bool good = is_installed &&
                rat_depend_satisfied(depend, installed.version, installed.release);
    if (good)
    {
        rat_info_free(&installed);
        return 0;
    }
    if (!remote)
    {
        int result = is_installed
                         ? rat_fail(r->err, "%s needs %s, and %s-%ld is installed; the repository "
                                            "does not have a newer one",
                                    who, text, installed.version, installed.release)
                         : rat_fail(r->err, "%s needs %s, which the repository does not have",
                                    who, depend->name);
        if (is_installed)
        {
            rat_info_free(&installed);
        }
        return result;
    }
    if (is_installed)
    {
        rat_info_free(&installed);
    }
    if (!rat_depend_satisfied(depend, remote->info.version, remote->info.release))
    {
        return rat_fail(r->err, "%s needs %s, and the repository has %s-%ld", who, text,
                        remote->info.version, remote->info.release);
    }
    return walk(r, remote, true);
}

/**
 * add the steps of a package: first those of its depends, then its own.
 * @param as_depend true when only another package needs it.
 */
static int walk(resolver_t *r, const rat_remote_t *remote, bool as_depend)
{
    int place = index_place(r->index, remote);
    if (r->step_of[place] >= 0)
    {
        if (!as_depend)
        {
            r->steps[r->step_of[place]].as_depend = false; // the person named it too
        }
        return 0;
    }
    if (r->states[place] == WALK_OPEN)
    {
        return fail_circle(r, remote->info.name);
    }
    r->states[place] = WALK_OPEN;
    r->path[r->depth++] = remote->info.name;
    for (int i = 0; i < remote->info.depend_count; i++)
    {
        if (walk_depend(r, remote->info.name, &remote->info.depends[i]) != 0)
        {
            return -1;
        }
    }
    r->depth--;
    r->states[place] = WALK_DONE;

    rat_info_t installed;
    rat_error_t ignored;
    bool upgrade = rat_info(r->rat, remote->info.name, &installed, &ignored) == 0;
    if (upgrade)
    {
        rat_info_free(&installed);
    }
    r->step_of[place] = r->count;
    r->steps[r->count++] = (rat_step_t){
        .remote = remote,
        .installed = upgrade,
        .as_depend = as_depend,
    };
    return 0;
}

int rat_resolve(rat_t *rat, const rat_index_t *index, const char *const *names, int count,
                rat_step_t **steps_out, int *count_out, rat_error_t *err)
{
    *steps_out = NULL;
    *count_out = 0;
    size_t n = index->count > 0 ? (size_t)index->count : 1;
    resolver_t r = {
        .rat = rat,
        .index = index,
        .states = calloc(n, sizeof(walk_t)),
        .step_of = malloc(n * sizeof(int)),
        .steps = calloc(n, sizeof(rat_step_t)),
        .path = calloc(n, sizeof(char *)),
        .err = err,
    };
    int result = -1;
    if (!r.states || !r.step_of || !r.steps || !r.path)
    {
        rat_fail(err, "out of memory");
        goto done;
    }
    for (size_t i = 0; i < n; i++)
    {
        r.step_of[i] = -1;
    }
    for (int i = 0; i < count; i++)
    {
        const rat_remote_t *remote = rat_index_find(index, names[i]);
        if (!remote)
        {
            rat_fail_missing(index, names[i], err);
            goto done;
        }
        if (walk(&r, remote, false) != 0)
        {
            goto done;
        }
    }
    result = 0;

done:
    if (result == 0)
    {
        *steps_out = r.steps;
        *count_out = r.count;
        r.steps = NULL;
    }
    free(r.states);
    free(r.step_of);
    free(r.steps);
    free(r.path);
    return result;
}

int rat_check_depends(rat_t *rat, const rat_info_t *info, rat_error_t *err)
{
    for (int i = 0; i < info->depend_count; i++)
    {
        const rat_depend_t *depend = &info->depends[i];
        char text[RAT_NAME_MAX + RAT_VERSION_MAX + 32];
        rat_depend_text(depend, text, sizeof(text));
        rat_info_t installed;
        rat_error_t ignored;
        if (rat_info(rat, depend->name, &installed, &ignored) != 0)
        {
            return rat_fail(err, "it needs %s, which is not installed (install it first, or use "
                                 "--force)",
                            depend->name);
        }
        bool good = rat_depend_satisfied(depend, installed.version, installed.release);
        int result = good ? 0
                          : rat_fail(err, "it needs %s, and %s-%ld is installed", text,
                                     installed.version, installed.release);
        rat_info_free(&installed);
        if (result != 0)
        {
            return -1;
        }
    }
    return 0;
}

int rat_check_dependents(rat_t *rat, const rat_info_t *info, rat_error_t *err)
{
    rat_info_t *infos;
    int count;
    if (rat_list(rat, &infos, &count, err) != 0)
    {
        return -1;
    }
    int result = 0;
    for (int i = 0; i < count && result == 0; i++)
    {
        for (int j = 0; j < infos[i].depend_count && result == 0; j++)
        {
            const rat_depend_t *depend = &infos[i].depends[j];
            if (strcmp(depend->name, info->name) == 0 &&
                !rat_depend_satisfied(depend, info->version, info->release))
            {
                char text[RAT_NAME_MAX + RAT_VERSION_MAX + 32];
                rat_depend_text(depend, text, sizeof(text));
                result = rat_fail(err, "%s needs %s, and this is %s-%ld", infos[i].name, text,
                                  info->version, info->release);
            }
        }
    }
    rat_infos_free(infos, count);
    return result;
}

int rat_check_needed(rat_t *rat, const char *name, rat_error_t *err)
{
    rat_info_t *infos;
    int count;
    if (rat_list(rat, &infos, &count, err) != 0)
    {
        return -1;
    }
    char names[RAT_ERROR_MAX / 2] = "";
    size_t used = 0;
    int found = 0;
    for (int i = 0; i < count; i++)
    {
        for (int j = 0; j < infos[i].depend_count; j++)
        {
            if (strcmp(infos[i].depends[j].name, name) == 0 && used < sizeof(names))
            {
                used += (size_t)snprintf(names + used, sizeof(names) - used, "%s%s",
                                         found ? ", " : "", infos[i].name);
                found++;
            }
        }
    }
    rat_infos_free(infos, count);
    if (found == 0)
    {
        return 0;
    }
    return rat_fail(err, "%s %s it (--force removes it anyway)", names,
                    found == 1 ? "needs" : "need");
}

/** the place of a name in a list that rat_list made, or -1 */
static int list_place(const rat_info_t *infos, int count, const char *name)
{
    int low = 0;
    int high = count - 1;
    while (low <= high)
    {
        int middle = low + (high - low) / 2;
        int order = strcmp(name, infos[middle].name);
        if (order == 0)
        {
            return middle;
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
    return -1;
}

int rat_unneeded(rat_t *rat, rat_info_t **infos_out, int *count_out, rat_error_t *err)
{
    *infos_out = NULL;
    *count_out = 0;
    rat_info_t *infos;
    int count;
    if (rat_list(rat, &infos, &count, err) != 0)
    {
        return -1;
    }
    // the packages that the person asked for are needed; then each depend
    // of a needed package, until no package is added
    bool *needed = calloc(count > 0 ? (size_t)count : 1, sizeof(bool));
    int *work = malloc((count > 0 ? (size_t)count : 1) * sizeof(int));
    if (!needed || !work)
    {
        free(needed);
        free(work);
        rat_infos_free(infos, count);
        return rat_fail(err, "out of memory");
    }
    int waiting = 0;
    for (int i = 0; i < count; i++)
    {
        if (!infos[i].as_depend)
        {
            needed[i] = true;
            work[waiting++] = i;
        }
    }
    while (waiting > 0)
    {
        const rat_info_t *info = &infos[work[--waiting]];
        for (int j = 0; j < info->depend_count; j++)
        {
            int place = list_place(infos, count, info->depends[j].name);
            if (place >= 0 && !needed[place])
            {
                needed[place] = true;
                work[waiting++] = place;
            }
        }
    }

    // the list keeps the packages that are not needed, in the same order
    int kept = 0;
    for (int i = 0; i < count; i++)
    {
        if (needed[i])
        {
            rat_info_free(&infos[i]);
        }
        else
        {
            infos[kept++] = infos[i];
        }
    }
    free(needed);
    free(work);
    *infos_out = infos;
    *count_out = kept;
    return 0;
}

void rat_steps_free(rat_step_t *steps)
{
    free(steps);
}
