/**
 * @file counts.c
 * @brief fsck.ext2, passes 4 and 5: the link counts, the bitmaps and the
 *        free counts, against what the other passes found.
 */

#include "fsck.h"

#include <stdlib.h>

bool check_links(fsck_t *fsck)
{
    for (uint32_t inode = INODE_ROOT; inode <= fsck->super.inodes_count; inode++)
    {
        bool reserved = inode < fsck->first_inode && inode != INODE_ROOT;
        if (reserved || !map_get(fsck->used_inodes, inode))
        {
            continue;
        }
        bool no_parent = inode != INODE_ROOT && fsck->parents[inode] == 0;
        if (fsck->modes[inode] == MODE_DIR && no_parent)
        {
            continue; // pass 3 reported it
        }
        if (fsck->names[inode] == 0)
        {
            problem(fsck, "Inode %u: it is in use, but has no name in any directory",
                    (unsigned)inode);
        }
        else if (fsck->names[inode] != fsck->links[inode])
        {
            problem(fsck, "Inode %u: the link count is %u, but it has %u", (unsigned)inode,
                    (unsigned)fsck->links[inode], (unsigned)fsck->names[inode]);
        }
    }
    return true;
}

/** one bitmap of a group, and what the passes found for it. */
typedef struct
{
    const char *what; // "blocks" or "inodes"
    uint32_t group;
    const uint8_t *disk;  // the bitmap of the group
    const uint8_t *found; // the map of the whole volume
    uint32_t first;       // the number of the first block or inode of the group
    uint32_t count;       // the blocks or inodes in the group
} bitmap_check_t;

/**
 * compare a bitmap with the map, and report the differences.
 * @return the number that is free, by the map.
 */
static uint32_t check_bitmap(fsck_t *fsck, const bitmap_check_t *check)
{
    uint32_t free_count = 0;
    uint32_t lost = 0;       // marked as used, but nothing uses it
    uint32_t unmarked = 0;   // used, but marked as free: new data can destroy it
    uint32_t first_lost = 0;
    uint32_t first_unmarked = 0;
    for (uint32_t i = 0; i < check->count; i++)
    {
        bool used = map_get(check->found, check->first + i);
        bool marked = map_get(check->disk, i);
        free_count += !used;
        if (marked && !used && lost++ == 0)
        {
            first_lost = check->first + i;
        }
        if (used && !marked && unmarked++ == 0)
        {
            first_unmarked = check->first + i;
        }
    }
    if (lost > 0)
    {
        problem(fsck, "Group %u: %u %s marked as used, but not in use (the first is %u)",
                (unsigned)check->group, (unsigned)lost, check->what, (unsigned)first_lost);
    }
    if (unmarked > 0)
    {
        problem(fsck, "Group %u: %u %s in use, but marked as free (the first is %u)",
                (unsigned)check->group, (unsigned)unmarked, check->what, (unsigned)first_unmarked);
    }

    // the bits after the end of the group must be set, so nothing takes them
    for (uint32_t i = check->count; i < fsck->block_size * 8u; i++)
    {
        if (!map_get(check->disk, i))
        {
            problem(fsck, "Group %u: the end of the bitmap of the %s is not filled",
                    (unsigned)check->group, check->what);
            break;
        }
    }
    return free_count;
}

/** report a count on the disk that is not the one found. */
static void check_count(fsck_t *fsck, const char *where, const char *what, uint32_t disk,
                        uint32_t found)
{
    if (disk != found)
    {
        problem(fsck, "%s: the number of %s is %u, but %u was found", where, what, (unsigned)disk,
                (unsigned)found);
    }
}

bool check_counts(fsck_t *fsck)
{
    uint8_t *bitmap = malloc(fsck->block_size);
    if (!bitmap)
    {
        return failed(fsck, "out of memory");
    }
    uint32_t free_blocks = 0;
    uint32_t free_inodes = 0;
    for (uint32_t group = 0; group < fsck->group_count; group++)
    {
        const disk_group_t *g = &fsck->groups[group];
        bitmap_check_t blocks = {"blocks", group, bitmap, fsck->used_blocks,
                                 group_start(fsck, group), group_blocks(fsck, group)};
        if (!read_block(fsck, g->block_bitmap, bitmap))
        {
            free(bitmap);
            return false;
        }
        uint32_t group_free_blocks = check_bitmap(fsck, &blocks);

        uint32_t per_group = fsck->super.inodes_per_group;
        bitmap_check_t inodes = {"inodes", group, bitmap, fsck->used_inodes,
                                 group * per_group + 1u, per_group};
        if (!read_block(fsck, g->inode_bitmap, bitmap))
        {
            free(bitmap);
            return false;
        }
        uint32_t group_free_inodes = check_bitmap(fsck, &inodes);

        uint32_t dirs = 0;
        for (uint32_t i = 0; i < per_group; i++)
        {
            dirs += fsck->modes[inodes.first + i] == MODE_DIR;
        }
        char where[32];
        snprintf(where, sizeof(where), "Group %u", (unsigned)group);
        check_count(fsck, where, "free blocks", g->free_blocks_count, group_free_blocks);
        check_count(fsck, where, "free inodes", g->free_inodes_count, group_free_inodes);
        check_count(fsck, where, "directories", g->used_dirs_count, dirs);
        free_blocks += group_free_blocks;
        free_inodes += group_free_inodes;
    }
    free(bitmap);
    check_count(fsck, "Superblock", "free blocks", fsck->super.free_blocks_count, free_blocks);
    check_count(fsck, "Superblock", "free inodes", fsck->super.free_inodes_count, free_inodes);
    return true;
}
