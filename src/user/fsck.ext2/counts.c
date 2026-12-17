/**
 * @file counts.c
 * @brief fsck.ext2, passes 4 and 5: the link counts, the bitmaps and the
 *        free counts, against what the other passes found.
 */

#include "repair.h"

#include <stdlib.h>
#include <string.h>

/** repair an inode without a name: free an empty one, and name the others. */
static bool repair_nameless(fsck_t *fsck, uint32_t number)
{
    disk_inode_t inode;
    if (!read_inode(fsck, number, &inode))
    {
        return false;
    }
    if (inode.size == 0 && inode.size_high == 0 && inode.blocks == 0)
    {
        clear_inode(&inode);
        return write_inode(fsck, number, &inode);
    }
    return rescue_inode(fsck, number);
}

static bool repair_link_count(fsck_t *fsck, uint32_t number)
{
    disk_inode_t inode;
    if (!read_inode(fsck, number, &inode))
    {
        return false;
    }
    inode.links_count = (uint16_t)fsck->names[number];
    return write_inode(fsck, number, &inode);
}

bool check_links(fsck_t *fsck)
{
    bool ok = true;
    for (uint32_t inode = INODE_ROOT; inode <= fsck->super.inodes_count && ok; inode++)
    {
        // an inode without a mode here has a bad one, which pass 1 reported
        bool reserved = inode < fsck->first_inode && inode != INODE_ROOT;
        if (reserved || !map_get(fsck->used_inodes, inode) || fsck->links[inode] == 0)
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
            if (fix_safe(fsck, "Inode %u: it is in use, but has no name in any directory",
                         (unsigned)inode))
            {
                ok = repair_nameless(fsck, inode);
            }
        }
        else if (fsck->names[inode] != fsck->links[inode] &&
                 fix_safe(fsck, "Inode %u: the link count is %u, but it has %u", (unsigned)inode,
                          (unsigned)fsck->links[inode], (unsigned)fsck->names[inode]))
        {
            ok = repair_link_count(fsck, inode);
        }
    }
    return ok;
}

/** one bitmap of a group, and what the passes found for it. */
typedef struct
{
    const char *what; // "blocks" or "inodes"
    uint32_t group;
    uint8_t *disk;        // the bitmap of the group
    const uint8_t *found; // the map of the whole volume
    uint32_t first;       // the number of the first block or inode of the group
    uint32_t count;       // the blocks or inodes in the group
} bitmap_check_t;

/**
 * compare a bitmap with the map, and report the differences.
 * @param changed gets true if a repair changed the bitmap.
 * @return the number that is free, by the map.
 */
static uint32_t check_bitmap(fsck_t *fsck, const bitmap_check_t *check, bool *changed)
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
    bool repair = false;
    if (lost > 0)
    {
        repair |= fix_safe(fsck, "Group %u: %u %s marked as used, but not in use (the first is %u)",
                (unsigned)check->group, (unsigned)lost, check->what, (unsigned)first_lost);
    }
    if (unmarked > 0)
    {
        repair |= fix_safe(fsck, "Group %u: %u %s in use, but marked as free (the first is %u)",
                (unsigned)check->group, (unsigned)unmarked, check->what, (unsigned)first_unmarked);
    }

    // the bits after the end of the group must be set, so nothing takes them
    for (uint32_t i = check->count; i < fsck->block_size * 8u; i++)
    {
        if (!map_get(check->disk, i))
        {
            repair |= fix_safe(fsck, "Group %u: the end of the bitmap of the %s is not filled",
                    (unsigned)check->group, check->what);
            break;
        }
    }

    if (repair)
    {
        memset(check->disk, 0xFF, fsck->block_size);
        for (uint32_t i = 0; i < check->count; i++)
        {
            if (!map_get(check->found, check->first + i))
            {
                check->disk[i / 8u] &= (uint8_t)~(1u << (i % 8u));
            }
        }
    }
    *changed = repair;
    return free_count;
}

/**
 * report a count on the disk that is not the one found.
 * @return true if the caller must write the count.
 */
static bool check_count(fsck_t *fsck, const char *where, const char *what, uint32_t disk,
                        uint32_t found)
{
    return disk != found &&
           fix_safe(fsck, "%s: the number of %s is %u, but %u was found", where, what,
                    (unsigned)disk, (unsigned)found);
}

/**
 * check the bitmaps and the counts of one group, and add its free blocks
 * and inodes to the sums.
 * @param changed gets true if a repair changed the descriptor.
 */
static bool check_group_counts(fsck_t *fsck, uint32_t group, uint32_t *free_blocks,
                               uint32_t *free_inodes, bool *changed)
{
    disk_group_t *g = &fsck->groups[group];
    uint32_t per_group = fsck->super.inodes_per_group;
    uint8_t *bitmap = malloc(fsck->block_size);
    if (!bitmap)
    {
        return failed(fsck, "out of memory");
    }

    bitmap_check_t blocks = {"blocks", group, bitmap, fsck->used_blocks,
                             group_start(fsck, group), group_blocks(fsck, group)};
    bitmap_check_t inodes = {"inodes", group, bitmap, fsck->used_inodes,
                             group * per_group + 1u, per_group};
    uint32_t group_free_blocks = 0;
    uint32_t group_free_inodes = 0;
    bool dirty = false;
    bool ok = read_block(fsck, g->block_bitmap, bitmap);
    if (ok)
    {
        group_free_blocks = check_bitmap(fsck, &blocks, &dirty);
        ok = !dirty || write_block(fsck, g->block_bitmap, bitmap);
    }
    ok = ok && read_block(fsck, g->inode_bitmap, bitmap);
    if (ok)
    {
        group_free_inodes = check_bitmap(fsck, &inodes, &dirty);
        ok = !dirty || write_block(fsck, g->inode_bitmap, bitmap);
    }
    free(bitmap);
    if (!ok)
    {
        return false;
    }

    uint32_t dirs = 0;
    for (uint32_t i = 0; i < per_group; i++)
    {
        dirs += fsck->modes[inodes.first + i] == MODE_DIR;
    }
    char where[32];
    snprintf(where, sizeof(where), "Group %u", (unsigned)group);
    if (check_count(fsck, where, "free blocks", g->free_blocks_count, group_free_blocks))
    {
        g->free_blocks_count = (uint16_t)group_free_blocks;
        *changed = true;
    }
    if (check_count(fsck, where, "free inodes", g->free_inodes_count, group_free_inodes))
    {
        g->free_inodes_count = (uint16_t)group_free_inodes;
        *changed = true;
    }
    if (check_count(fsck, where, "directories", g->used_dirs_count, dirs))
    {
        g->used_dirs_count = (uint16_t)dirs;
        *changed = true;
    }
    *free_blocks += group_free_blocks;
    *free_inodes += group_free_inodes;
    return true;
}

bool check_counts(fsck_t *fsck)
{
    uint32_t free_blocks = 0;
    uint32_t free_inodes = 0;
    bool groups_changed = false;
    for (uint32_t group = 0; group < fsck->group_count; group++)
    {
        if (!check_group_counts(fsck, group, &free_blocks, &free_inodes, &groups_changed))
        {
            return false;
        }
    }

    disk_superblock_t *sb = &fsck->super;
    bool super_changed = false;
    if (check_count(fsck, "Superblock", "free blocks", sb->free_blocks_count, free_blocks))
    {
        sb->free_blocks_count = free_blocks;
        super_changed = true;
    }
    if (check_count(fsck, "Superblock", "free inodes", sb->free_inodes_count, free_inodes))
    {
        sb->free_inodes_count = free_inodes;
        super_changed = true;
    }
    return (!groups_changed || write_groups(fsck)) && (!super_changed || write_super(fsck));
}
