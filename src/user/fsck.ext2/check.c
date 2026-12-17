/**
 * @file check.c
 * @brief fsck.ext2: the reports, and the rounds of the passes.
 */

#include "fsck.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// a repair can uncover a new problem, so there is more than one round. this
// limit only stops repairs that work against each other
#define ROUNDS_MAX 50u

/**
 * print and count a problem.
 * @param repair true if the mode lets fsck.ext2 repair it.
 * @return true if the caller must repair it.
 */
static bool report(fsck_t *fsck, bool repair, const char *format, va_list args)
{
    if (fsck->stop)
    {
        return false;
    }
    fsck->problems++;
    vfprintf(fsck->out, format, args);
    fputs(repair ? " (repaired)\n" : "\n", fsck->out);
    if (repair)
    {
        fsck->repairs++;
    }
    else if (fsck->mode == FSCK_PREEN)
    {
        fsck->stop = true;
    }
    return repair;
}

bool fix(fsck_t *fsck, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    bool repair = report(fsck, fsck->mode == FSCK_REPAIR, format, args);
    va_end(args);
    return repair;
}

bool fix_safe(fsck_t *fsck, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    bool repair = report(fsck, fsck->mode != FSCK_CHECK, format, args);
    va_end(args);
    return repair;
}

void problem(fsck_t *fsck, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    report(fsck, false, format, args);
    va_end(args);
}

bool failed(fsck_t *fsck, const char *format, ...)
{
    if (!fsck->out)
    {
        return false;
    }
    fprintf(fsck->out, "fsck.ext2: %s: ", fsck->name);
    va_list args;
    va_start(args, format);
    vfprintf(fsck->out, format, args);
    va_end(args);
    fputc('\n', fsck->out);
    return false;
}

static bool make_maps(fsck_t *fsck)
{
    size_t blocks = fsck->super.blocks_count / 8u + 1u;
    size_t inodes = (size_t)fsck->super.inodes_count + 1u;
    fsck->used_blocks = calloc(blocks, 1);
    fsck->attr_blocks = calloc(blocks, 1);
    fsck->used_inodes = calloc(inodes / 8u + 1u, 1);
    fsck->modes = calloc(inodes, sizeof(*fsck->modes));
    fsck->links = calloc(inodes, sizeof(*fsck->links));
    fsck->names = calloc(inodes, sizeof(*fsck->names));
    fsck->parents = calloc(inodes, sizeof(*fsck->parents));
    fsck->dotdots = calloc(inodes, sizeof(*fsck->dotdots));
    if (!fsck->used_blocks || !fsck->attr_blocks || !fsck->used_inodes || !fsck->modes ||
        !fsck->links || !fsck->names || !fsck->parents || !fsck->dotdots)
    {
        return failed(fsck, "out of memory");
    }
    return true;
}

/** empty the maps for the next round. */
static void clear_maps(fsck_t *fsck)
{
    size_t blocks = fsck->super.blocks_count / 8u + 1u;
    size_t inodes = (size_t)fsck->super.inodes_count + 1u;
    memset(fsck->used_blocks, 0, blocks);
    memset(fsck->attr_blocks, 0, blocks);
    memset(fsck->used_inodes, 0, inodes / 8u + 1u);
    memset(fsck->modes, 0, inodes * sizeof(*fsck->modes));
    memset(fsck->links, 0, inodes * sizeof(*fsck->links));
    memset(fsck->names, 0, inodes * sizeof(*fsck->names));
    memset(fsck->parents, 0, inodes * sizeof(*fsck->parents));
    memset(fsck->dotdots, 0, inodes * sizeof(*fsck->dotdots));
    fsck->dir_block_count = 0;
}

bool check_super_copy(fsck_t *fsck)
{
    if (!fsck->from_backup)
    {
        return true;
    }
    if (!fix(fsck, "The superblock or the group descriptors are damaged, but their "
                   "copies in group 1 are good"))
    {
        return true;
    }
    fsck->from_backup = false;
    return write_groups(fsck) && write_super(fsck);
}

/**
 * do the passes up to the first that repairs something.
 * @return true, or false with a message if the check cannot go on.
 */
static bool run_round(fsck_t *fsck)
{
    static bool (*const passes[])(fsck_t *) = {
        check_super_copy, check_inodes, check_dirs, check_connections, check_links, check_counts};

    clear_maps(fsck);
    fsck->problems = 0;
    fsck->repairs = 0;
    for (size_t i = 0; i < sizeof(passes) / sizeof(passes[0]); i++)
    {
        if (!passes[i](fsck))
        {
            return false;
        }
        if (fsck->repairs > 0 || fsck->stop)
        {
            break;
        }
    }
    return true;
}

/** print the number of files and blocks that are used, as e2fsck. */
static void print_usage(const fsck_t *fsck)
{
    uint32_t files = 0;
    for (uint32_t inode = 1; inode <= fsck->super.inodes_count; inode++)
    {
        files += map_get(fsck->used_inodes, inode);
    }
    uint32_t blocks = fsck->super.first_data_block; // a boot block counts as used
    for (uint32_t block = fsck->super.first_data_block; block < fsck->super.blocks_count; block++)
    {
        blocks += map_get(fsck->used_blocks, block);
    }
    fprintf(fsck->out, "%s: %u/%u files, %u/%u blocks\n", fsck->name, (unsigned)files,
            (unsigned)fsck->super.inodes_count, (unsigned)blocks,
            (unsigned)fsck->super.blocks_count);
}

/** write the result of the check into the state of the volume. */
static bool write_state(fsck_t *fsck, bool clean)
{
    if (clean)
    {
        fsck->super.state = STATE_VALID;
        fsck->super.mnt_count = 0;
        fsck->super.lastcheck = (uint32_t)time(NULL);
    }
    else
    {
        fsck->super.state = STATE_ERROR;
    }
    // the repairs must be on the media before the volume is marked clean
    return flush_volume(fsck) && write_super(fsck) && flush_volume(fsck);
}

int fsck_check(fsck_t *fsck)
{
    if (!make_maps(fsck))
    {
        return FSCK_FAILED;
    }
    uint32_t repairs = 0;
    for (uint32_t round = 0; round < ROUNDS_MAX; round++)
    {
        if (!run_round(fsck))
        {
            return FSCK_FAILED;
        }
        repairs += fsck->repairs;
        // a power cut in the middle of the repairs must lead to a new check
        if (repairs > 0 && (fsck->super.state & STATE_VALID) && !write_state(fsck, false))
        {
            return FSCK_FAILED;
        }
        if (fsck->repairs == 0 || fsck->stop)
        {
            break;
        }
    }

    bool clean = fsck->problems == 0;
    // a superblock from a backup is not written unless it was repaired
    if (fsck->mode != FSCK_CHECK && !fsck->from_backup && !write_state(fsck, clean))
    {
        return FSCK_FAILED;
    }
    if (fsck->stop)
    {
        fprintf(fsck->out, "%s: this repair can lose data; run \"fsck.ext2 -y\" to do it\n",
                fsck->name);
        return FSCK_LEFT;
    }
    print_usage(fsck);
    if (clean && repairs == 0)
    {
        return FSCK_OK;
    }
    if (clean)
    {
        fprintf(fsck->out, "%s: repaired\n", fsck->name);
        return FSCK_REPAIRED;
    }
    fprintf(fsck->out, "%s: %u problem%s found; %s\n", fsck->name, (unsigned)fsck->problems,
            fsck->problems == 1 ? "" : "s",
            fsck->mode == FSCK_CHECK ? "nothing was changed" : "not all can be repaired");
    return FSCK_LEFT;
}
