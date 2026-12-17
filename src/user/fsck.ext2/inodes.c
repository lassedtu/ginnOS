/**
 * @file inodes.c
 * @brief fsck.ext2, pass 1: each inode, the blocks it uses, and the maps
 *        of the used blocks and inodes.
 */

#include "fsck.h"

#include <stdlib.h>

// an inode with more bad block numbers than this is not read further
#define BAD_BLOCKS_MAX 12u

// the blocks of one inode, while they are counted
typedef struct
{
    uint32_t inode;
    bool is_dir;
    bool stop;        // too many bad block numbers
    uint32_t bad;     // block numbers outside the volume
    uint64_t used;    // blocks, with the indirect blocks
    uint64_t data;    // data blocks, without the holes
    uint64_t end;     // the index after the last data block
    bool failed;      // a read failed, with a message
} walk_t;

/** true if a group has a copy of the superblock and the descriptors. */
static bool group_has_super(const fsck_t *fsck, uint32_t group)
{
    if (group <= 1 || !(fsck->super.feature_ro_compat & RO_COMPAT_SPARSE))
    {
        return true;
    }
    // sparse: the groups that are a power of 3, 5 or 7
    for (uint32_t base = 3; base <= 7; base += 2)
    {
        uint32_t left = group;
        while (left % base == 0)
        {
            left /= base;
        }
        if (left == 1)
        {
            return true;
        }
    }
    return false;
}

/** mark blocks that hold the structure of the volume. */
static void claim_structure(fsck_t *fsck, uint32_t group, uint32_t first, uint32_t count,
                            const char *what)
{
    for (uint32_t i = 0; i < count && first + i < fsck->super.blocks_count; i++)
    {
        if (map_get(fsck->used_blocks, first + i))
        {
            problem(fsck, "Group %u: block %u of the %s is used two times", (unsigned)group,
                    (unsigned)(first + i), what);
        }
        map_set(fsck->used_blocks, first + i);
    }
}

/** mark the superblocks, descriptors, bitmaps and inode tables. */
static void claim_groups(fsck_t *fsck)
{
    uint32_t per_block = fsck->block_size / (uint32_t)sizeof(disk_group_t);
    uint32_t descriptors = (fsck->group_count + per_block - 1u) / per_block;
    if (fsck->super.feature_compat & COMPAT_RESIZE_INODE)
    {
        descriptors += fsck->super.reserved_gdt_blocks;
    }
    uint32_t inodes_per_block = fsck->block_size / fsck->inode_size;
    uint32_t table = (fsck->super.inodes_per_group + inodes_per_block - 1u) / inodes_per_block;

    for (uint32_t group = 0; group < fsck->group_count; group++)
    {
        if (group_has_super(fsck, group))
        {
            claim_structure(fsck, group, group_start(fsck, group), 1, "superblock");
            claim_structure(fsck, group, group_start(fsck, group) + 1u, descriptors,
                            "group descriptors");
        }
        const disk_group_t *g = &fsck->groups[group];
        claim_structure(fsck, group, g->block_bitmap, 1, "block bitmap");
        claim_structure(fsck, group, g->inode_bitmap, 1, "inode bitmap");
        claim_structure(fsck, group, g->inode_table, table, "inode table");
    }
}

/**
 * count a block number of an inode, and mark its block.
 * @return true if the block is good and was not used before.
 */
static bool claim_block(fsck_t *fsck, walk_t *walk, uint32_t block)
{
    if (!block_in_range(fsck, block))
    {
        problem(fsck, "Inode %u: block number %u is outside the file system",
                (unsigned)walk->inode, (unsigned)block);
        walk->bad++;
        if (walk->bad > BAD_BLOCKS_MAX)
        {
            problem(fsck, "Inode %u: too many bad block numbers; the rest is not checked",
                    (unsigned)walk->inode);
            walk->stop = true;
        }
        return false;
    }
    walk->used++;
    if (map_get(fsck->used_blocks, block))
    {
        problem(fsck, "Inode %u: block %u is also used for something else", (unsigned)walk->inode,
                (unsigned)block);
        return false;
    }
    map_set(fsck->used_blocks, block);
    return true;
}

/** remember a block of a directory for pass 2. */
static bool add_dir_block(fsck_t *fsck, uint32_t dir, uint32_t index, uint32_t block)
{
    if (fsck->dir_block_count == fsck->dir_block_max)
    {
        uint32_t max = fsck->dir_block_max ? fsck->dir_block_max * 2u : 64u;
        dir_block_t *more = realloc(fsck->dir_blocks, max * sizeof(*more));
        if (!more)
        {
            return failed(fsck, "out of memory");
        }
        fsck->dir_blocks = more;
        fsck->dir_block_max = max;
    }
    fsck->dir_blocks[fsck->dir_block_count++] = (dir_block_t){dir, index, block};
    return true;
}

/**
 * walk one block number and the block numbers under it.
 * @param depth 0 for a data block, 1 to 3 for an indirect block.
 * @param index the index in the file of the first data block under it.
 */
static void walk_block(fsck_t *fsck, walk_t *walk, uint32_t block, uint32_t depth, uint64_t index)
{
    if (block == 0 || walk->stop || walk->failed)
    {
        return; // 0 is a hole
    }
    bool good = claim_block(fsck, walk, block);
    if (depth == 0)
    {
        walk->data++;
        walk->end = index + 1u;
        if (good && walk->is_dir && !add_dir_block(fsck, walk->inode, (uint32_t)index, block))
        {
            walk->failed = true;
        }
        return;
    }
    if (!good)
    {
        // a block that was read for another inode, or in a circle, must not
        // be read again: the work could grow without an end
        return;
    }

    uint32_t count = fsck->block_size / (uint32_t)sizeof(uint32_t);
    uint32_t *numbers = malloc(fsck->block_size);
    if (!numbers)
    {
        walk->failed = !failed(fsck, "out of memory");
        return;
    }
    if (!read_block(fsck, block, numbers))
    {
        walk->failed = true;
    }
    uint64_t span = 1; // the data blocks under each number
    for (uint32_t i = 1; i < depth; i++)
    {
        span *= count;
    }
    for (uint32_t i = 0; i < count && !walk->failed && !walk->stop; i++)
    {
        walk_block(fsck, walk, numbers[i], depth - 1u, index + i * span);
    }
    free(numbers);
}

/** count the extended attributes of an inode; inodes can share the block. */
static void check_attributes(fsck_t *fsck, walk_t *walk, uint32_t block)
{
    if (block == 0)
    {
        return;
    }
    if (block_in_range(fsck, block) && map_get(fsck->attr_blocks, block))
    {
        walk->used++;
        return;
    }
    if (claim_block(fsck, walk, block))
    {
        map_set(fsck->attr_blocks, block);
    }
}

/** check the size of an inode against the blocks that it has. */
static void check_size(fsck_t *fsck, const disk_inode_t *inode, const walk_t *walk)
{
    uint16_t type = inode->mode & MODE_TYPE;
    uint64_t size = inode->size;
    bool good = true;
    if (type == MODE_FILE)
    {
        size |= (uint64_t)inode->size_high << 32;
        // a file can have a hole at its end, and one block after the end:
        // a write that a power cut stopped leaves it. e2fsck allows it too
        good = walk->end == 0 || size >= (walk->end - 1u) * fsck->block_size;
    }
    else if (type == MODE_DIR)
    {
        // a directory has no holes
        good = size != 0 && size == walk->end * fsck->block_size && walk->data == walk->end;
    }
    else if (type == MODE_SYMLINK)
    {
        good = size != 0 && size < fsck->block_size && walk->end == 1;
    }
    if (!good)
    {
        problem(fsck, "Inode %u: the size %llu does not fit its blocks", (unsigned)walk->inode,
                (unsigned long long)size);
    }
}

/** walk all the blocks of an inode, and check the block count and the size. */
static bool check_blocks(fsck_t *fsck, uint32_t number, const disk_inode_t *inode)
{
    walk_t walk = {.inode = number, .is_dir = (inode->mode & MODE_TYPE) == MODE_DIR};
    if (number == INODE_RESIZE && (fsck->super.feature_compat & COMPAT_RESIZE_INODE))
    {
        // it lists the reserved descriptor blocks of every group, which are
        // marked already. only the block with the list is its own
        if (inode->block[SLOT_DOUBLE] != 0)
        {
            claim_block(fsck, &walk, inode->block[SLOT_DOUBLE]);
        }
        return true;
    }

    if (inode->flags & (FLAG_EXTENTS | FLAG_INLINE_DATA))
    {
        // the file system does not have these features, or fsck_open fails
        problem(fsck, "Inode %u: the flags 0x%x are not valid", (unsigned)number,
                (unsigned)inode->flags);
    }

    check_attributes(fsck, &walk, inode->file_acl);
    uint32_t sectors_per_block = fsck->block_size / 512u;
    uint16_t type = inode->mode & MODE_TYPE;
    // a short symbolic link has its target in the inode, where the block
    // numbers are. a device has its number there, and a pipe has nothing
    bool short_link = type == MODE_SYMLINK && inode->blocks == walk.used * sectors_per_block;
    if (short_link)
    {
        if (inode->size == 0 || inode->size >= sizeof(inode->block))
        {
            problem(fsck, "Inode %u: the symbolic link has a bad length", (unsigned)number);
        }
        return true;
    }
    if (type == MODE_FILE || type == MODE_DIR || type == MODE_SYMLINK ||
        number == INODE_BAD_BLOCKS)
    {
        uint64_t per_block = fsck->block_size / sizeof(uint32_t);
        for (uint32_t slot = 0; slot < DIRECT_BLOCKS; slot++)
        {
            walk_block(fsck, &walk, inode->block[slot], 0, slot);
        }
        uint64_t index = DIRECT_BLOCKS;
        walk_block(fsck, &walk, inode->block[SLOT_INDIRECT], 1, index);
        index += per_block;
        walk_block(fsck, &walk, inode->block[SLOT_DOUBLE], 2, index);
        index += per_block * per_block;
        walk_block(fsck, &walk, inode->block[SLOT_TRIPLE], 3, index);
        if (walk.failed)
        {
            return false;
        }
    }
    if (walk.bad > 0)
    {
        return true; // the counts cannot be right
    }
    if (inode->blocks != walk.used * sectors_per_block)
    {
        problem(fsck, "Inode %u: the block count is %u, but it uses %llu", (unsigned)number,
                (unsigned)inode->blocks, (unsigned long long)(walk.used * sectors_per_block));
    }
    if (number != INODE_BAD_BLOCKS)
    {
        check_size(fsck, inode, &walk);
    }
    return true;
}

static bool type_is_valid(uint16_t mode)
{
    switch (mode & MODE_TYPE)
    {
    case MODE_FIFO:
    case MODE_CHAR:
    case MODE_DIR:
    case MODE_BLOCK:
    case MODE_FILE:
    case MODE_SYMLINK:
    case MODE_SOCKET:
        return true;
    default:
        return false;
    }
}

/** check one inode of the table. */
static bool check_inode(fsck_t *fsck, uint32_t number, const disk_inode_t *inode)
{
    bool reserved = number < fsck->first_inode && number != INODE_ROOT;
    if (reserved)
    {
        map_set(fsck->used_inodes, number);
        // most of the reserved inodes are empty. the list of bad blocks has
        // no link and no mode
        if (number == INODE_BAD_BLOCKS || inode->links_count != 0)
        {
            return check_blocks(fsck, number, inode);
        }
        return true;
    }
    if (inode->links_count == 0)
    {
        return true; // free, or deleted: pass 5 sees what it still holds
    }

    map_set(fsck->used_inodes, number);
    fsck->links[number] = inode->links_count;
    if (!type_is_valid(inode->mode))
    {
        problem(fsck, "Inode %u: the mode 0%o is not valid", (unsigned)number,
                (unsigned)inode->mode);
        return true;
    }
    fsck->modes[number] = inode->mode & MODE_TYPE;
    if (inode->dtime != 0)
    {
        problem(fsck, "Inode %u: it is in use, but has a deletion time", (unsigned)number);
    }
    return check_blocks(fsck, number, inode);
}

bool check_inodes(fsck_t *fsck)
{
    claim_groups(fsck);

    uint8_t *table = malloc(fsck->block_size);
    if (!table)
    {
        return failed(fsck, "out of memory");
    }
    uint32_t per_block = fsck->block_size / fsck->inode_size;
    bool ok = true;
    for (uint32_t index = 0; index < fsck->super.inodes_count && ok; index++)
    {
        uint32_t group = index / fsck->super.inodes_per_group;
        uint32_t slot = index % fsck->super.inodes_per_group;
        if (slot % per_block == 0)
        {
            ok = read_block(fsck, fsck->groups[group].inode_table + slot / per_block, table);
        }
        if (ok)
        {
            const uint8_t *inode = table + (slot % per_block) * fsck->inode_size;
            ok = check_inode(fsck, index + 1u, (const disk_inode_t *)inode);
        }
    }
    free(table);

    if (ok && fsck->modes[INODE_ROOT] != MODE_DIR)
    {
        problem(fsck, "Inode %u: the root is not a directory", INODE_ROOT);
    }
    return ok;
}
