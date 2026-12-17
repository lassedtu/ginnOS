/**
 * @file inodes.c
 * @brief fsck.ext2, pass 1: each inode, the blocks it uses, and the maps
 *        of the used blocks and inodes.
 */

#include "repair.h"

#include <stdlib.h>
#include <string.h>

// the messages about bad block numbers for one inode
#define BAD_BLOCKS_SHOWN 12u

// a directory with more holes than this has a wrong block number far after
// its end. the holes are not filled then
#define DIR_HOLES_MAX 64u

// the link that a block number has: in an inode, or in an indirect block
typedef struct
{
    uint32_t inode;
    uint32_t block; // the indirect block, or 0 for the inode
    uint32_t index; // in that block, or in the inode
} place_t;

// a repair that needs free blocks. it waits until the maps are complete
typedef struct
{
    place_t place;
    uint32_t block; // the block to copy, or 0 to fill the holes of a directory
    uint32_t end;   // the number of blocks of that directory
} late_repair_t;

typedef struct
{
    late_repair_t *items;
    uint32_t count;
    uint32_t max;
} late_list_t;

// the blocks of one inode, while they are counted
typedef struct
{
    uint32_t inode;
    bool is_dir;
    uint32_t bad;     // block numbers outside the volume
    uint64_t used;    // blocks, with the indirect blocks
    uint64_t data;    // data blocks, without the holes
    uint64_t end;     // the index after the last data block
    bool failed;      // the check cannot go on
    late_list_t *late;
} walk_t;

typedef enum
{
    CLAIM_GOOD,
    CLAIM_OUTSIDE, // not a block of the volume
    CLAIM_SHARED,  // something else uses the block
} claim_t;

static bool add_late(fsck_t *fsck, late_list_t *list, late_repair_t item)
{
    if (list->count == list->max)
    {
        uint32_t max = list->max ? list->max * 2u : 16u;
        late_repair_t *more = realloc(list->items, max * sizeof(*more));
        if (!more)
        {
            return failed(fsck, "out of memory");
        }
        list->items = more;
        list->max = max;
    }
    list->items[list->count++] = item;
    return true;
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
    uint32_t descriptors = descriptor_blocks(fsck);
    uint32_t table = table_blocks(fsck);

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

/** mark a block as used. */
static claim_t claim_block(fsck_t *fsck, uint32_t block)
{
    if (!block_in_range(fsck, block))
    {
        return CLAIM_OUTSIDE;
    }
    if (map_get(fsck->used_blocks, block))
    {
        return CLAIM_SHARED;
    }
    map_set(fsck->used_blocks, block);
    return CLAIM_GOOD;
}

/** report a block number outside the volume. @return true if it must be removed. */
static bool fix_outside(fsck_t *fsck, walk_t *walk, uint32_t block)
{
    walk->bad++;
    if (walk->bad <= BAD_BLOCKS_SHOWN)
    {
        return fix(fsck, "Inode %u: block number %u is outside the file system",
                   (unsigned)walk->inode, (unsigned)block);
    }
    if (walk->bad == BAD_BLOCKS_SHOWN + 1u)
    {
        return fix(fsck, "Inode %u: it has more bad block numbers", (unsigned)walk->inode);
    }
    return fsck->mode == FSCK_REPAIR; // in silence: it can be thousands
}

/**
 * walk one block number and the block numbers under it.
 * @param number the block number; a repair can set it to 0, a hole.
 * @param place where the number is.
 * @param depth 0 for a data block, 1 to 3 for an indirect block.
 * @param index the index in the file of the first data block under it.
 */
static void walk_block(fsck_t *fsck, walk_t *walk, uint32_t *number, place_t place,
                       uint32_t depth, uint64_t index)
{
    uint32_t block = *number;
    if (block == 0 || walk->failed)
    {
        return; // 0 is a hole
    }
    claim_t claim = claim_block(fsck, block);
    if (claim == CLAIM_OUTSIDE)
    {
        if (fix_outside(fsck, walk, block))
        {
            *number = 0;
        }
        return;
    }
    walk->used++;
    if (depth == 0)
    {
        walk->data++;
        walk->end = index + 1u;
    }
    if (claim == CLAIM_SHARED)
    {
        // a block that was read for another inode, or in a circle, must not
        // be read again: the work could grow without an end
        if (!fix(fsck, "Inode %u: block %u is also used for something else",
                 (unsigned)walk->inode, (unsigned)block))
        {
            return;
        }
        if (depth == 0)
        {
            // nobody knows whose data it is: each file gets a copy
            walk->failed = !add_late(fsck, walk->late, (late_repair_t){place, block, 0});
        }
        else
        {
            // copies of the block numbers would share every block under them
            *number = 0;
        }
        return;
    }
    if (depth == 0)
    {
        if (walk->is_dir && !add_dir_block(fsck, walk->inode, (uint32_t)index, block))
        {
            walk->failed = true;
        }
        return;
    }

    uint32_t count = fsck->block_size / (uint32_t)sizeof(uint32_t);
    uint32_t *numbers = malloc(fsck->block_size);
    if (!numbers)
    {
        walk->failed = !failed(fsck, "out of memory");
        return;
    }
    walk->failed = !read_block(fsck, block, numbers);
    uint64_t span = 1; // the data blocks under each number
    for (uint32_t i = 1; i < depth; i++)
    {
        span *= count;
    }
    bool changed = false;
    for (uint32_t i = 0; i < count && !walk->failed; i++)
    {
        uint32_t before = numbers[i];
        place_t child = {walk->inode, block, i};
        walk_block(fsck, walk, &numbers[i], child, depth - 1u, index + i * span);
        changed |= numbers[i] != before;
    }
    if (changed && !walk->failed)
    {
        walk->failed = !write_block(fsck, block, numbers);
    }
    free(numbers);
}

/** check the extended attributes of an inode; inodes can share the block. */
static void check_attributes(fsck_t *fsck, walk_t *walk, disk_inode_t *inode)
{
    uint32_t block = inode->file_acl;
    if (block == 0)
    {
        return;
    }
    if (block_in_range(fsck, block) && map_get(fsck->attr_blocks, block))
    {
        walk->used++;
        return;
    }
    if (claim_block(fsck, block) == CLAIM_GOOD)
    {
        map_set(fsck->attr_blocks, block);
        walk->used++;
        return;
    }
    if (fix(fsck, "Inode %u: the block %u of the extended attributes is wrong",
            (unsigned)walk->inode, (unsigned)block))
    {
        inode->file_acl = 0;
        return;
    }
    walk->used++;
}

/** check the size of a regular file against the blocks that it has. */
static void check_file_size(fsck_t *fsck, disk_inode_t *inode, const walk_t *walk)
{
    // a file can have a hole at its end, and one block after the end: a
    // write that a power cut stopped leaves it. e2fsck allows it too
    uint64_t size = inode->size | (uint64_t)inode->size_high << 32;
    uint64_t numbers = fsck->block_size / sizeof(uint32_t);
    uint64_t max = DIRECT_BLOCKS + numbers + numbers * numbers + numbers * numbers * numbers;
    if (size <= max * fsck->block_size &&
        (walk->end == 0 || size >= (walk->end - 1u) * fsck->block_size))
    {
        return;
    }
    if (fix_safe(fsck, "Inode %u: the size %llu does not fit its blocks", (unsigned)walk->inode,
                 (unsigned long long)size))
    {
        size = walk->end * fsck->block_size;
        inode->size = (uint32_t)size;
        inode->size_high = (uint32_t)(size >> 32);
    }
}

/** check the size of a directory. it has no holes, and at least one block. */
static void check_dir_size(fsck_t *fsck, disk_inode_t *inode, walk_t *walk)
{
    uint64_t size = walk->end * fsck->block_size;
    if (walk->end != 0 && walk->data == walk->end)
    {
        if (inode->size != size &&
            fix_safe(fsck, "Inode %u: the size %u does not fit its blocks",
                     (unsigned)walk->inode, (unsigned)inode->size))
        {
            inode->size = (uint32_t)size;
        }
        return;
    }
    if (!fix(fsck, "Inode %u: the directory has no block at %s", (unsigned)walk->inode,
             walk->end == 0 ? "its start" : "some places"))
    {
        return;
    }
    if (walk->end - walk->data > DIR_HOLES_MAX)
    {
        // remove the last blocks. what they name goes to /lost+found
        uint32_t slot = SLOTS - 1u;
        while (slot > 0 && inode->block[slot] == 0)
        {
            slot--;
        }
        inode->block[slot] = 0;
        return;
    }
    uint32_t end = walk->end ? (uint32_t)walk->end : 1u;
    late_repair_t fill = {.place = {.inode = walk->inode}, .end = end};
    walk->failed = !add_late(fsck, walk->late, fill);
}

/** true if the only block number of an inode is the first, and it is good. */
static bool has_one_block(const fsck_t *fsck, const disk_inode_t *inode)
{
    for (uint32_t slot = 1; slot < SLOTS; slot++)
    {
        if (inode->block[slot] != 0)
        {
            return false;
        }
    }
    return block_in_range(fsck, inode->block[0]);
}

/**
 * true if a symbolic link has its target in the inode.
 * @param empty_count the block count of an inode without data blocks.
 */
static bool is_short_link(const fsck_t *fsck, const disk_inode_t *inode, uint32_t empty_count)
{
    if ((inode->mode & MODE_TYPE) != MODE_SYMLINK)
    {
        return false;
    }
    // the length decides, as in the kernel: the block count can be wrong.
    // for a wrong length: text is seldom one good block number
    return inode->size < sizeof(inode->block) ||
           (inode->blocks == empty_count && !has_one_block(fsck, inode));
}

/**
 * check a symbolic link whose target is in the inode, where the block
 * numbers are in a file.
 */
static void check_short_link(fsck_t *fsck, uint32_t number, disk_inode_t *inode)
{
    const char *target = (const char *)inode->block;
    uint32_t length = (uint32_t)strnlen(target, sizeof(inode->block));
    if (length != 0 && length < sizeof(inode->block) && inode->size == length)
    {
        return;
    }
    if (!fix(fsck, "Inode %u: the symbolic link has a bad length", (unsigned)number))
    {
        return;
    }
    if (length == 0 || length >= sizeof(inode->block))
    {
        clear_inode(inode);
        return;
    }
    inode->size = length;
}

/** check the fields and flags that ext2 does not use. */
static void check_ext4_fields(fsck_t *fsck, uint32_t number, disk_inode_t *inode)
{
    bool is_dir = (inode->mode & MODE_TYPE) == MODE_DIR;
    uint32_t known = is_dir ? FLAGS_KNOWN : FLAGS_KNOWN & ~FLAG_INDEX;
    if ((inode->flags & ~known) &&
        fix(fsck, "Inode %u: the flags 0x%x are not valid", (unsigned)number,
            (unsigned)inode->flags))
    {
        inode->flags &= known;
    }

    uint32_t high; // the high halves of the block count and of file_acl
    memcpy(&high, inode->osd2, sizeof(high));
    uint16_t type = inode->mode & MODE_TYPE;
    bool size_high_ok = type == MODE_FILE || inode->size_high == 0;
    bool size_ok = type == MODE_FILE || is_dir || type == MODE_SYMLINK || inode->size == 0;
    if ((high != 0 || inode->faddr != 0 || !size_high_ok || !size_ok) &&
        fix(fsck, "Inode %u: fields that must be empty have values", (unsigned)number))
    {
        memset(inode->osd2, 0, sizeof(high));
        inode->faddr = 0;
        inode->size_high = size_high_ok ? inode->size_high : 0;
        inode->size = size_ok ? inode->size : 0;
    }
}

/** check all the blocks of an inode, the block count and the size. */
static bool check_blocks(fsck_t *fsck, uint32_t number, disk_inode_t *inode, late_list_t *late)
{
    uint16_t type = inode->mode & MODE_TYPE;
    walk_t walk = {.inode = number, .is_dir = type == MODE_DIR, .late = late};
    if (number == INODE_RESIZE && (fsck->super.feature_compat & COMPAT_RESIZE_INODE))
    {
        // it lists the reserved descriptor blocks of every group, which are
        // marked already. only the block with the list is its own
        uint32_t list = inode->block[SLOT_DOUBLE];
        if (list != 0 && claim_block(fsck, list) != CLAIM_GOOD)
        {
            problem(fsck, "Inode %u: the block %u with the reserved blocks is wrong",
                    (unsigned)number, (unsigned)list);
        }
        return true;
    }

    check_ext4_fields(fsck, number, inode);
    check_attributes(fsck, &walk, inode);
    uint32_t sectors_per_block = fsck->block_size / 512u;
    bool short_link = is_short_link(fsck, inode, (uint32_t)walk.used * sectors_per_block);
    if (short_link)
    {
        check_short_link(fsck, number, inode);
        if (inode->links_count == 0)
        {
            return true; // it was cleared
        }
    }
    else if (type == MODE_FILE || type == MODE_DIR || type == MODE_SYMLINK ||
             number == INODE_BAD_BLOCKS)
    {
        uint64_t index = 0;
        uint64_t span = 1;
        for (uint32_t slot = 0; slot < SLOTS; slot++)
        {
            uint32_t depth = slot < DIRECT_BLOCKS ? 0 : slot - DIRECT_BLOCKS + 1u;
            if (depth > 0)
            {
                span *= fsck->block_size / sizeof(uint32_t);
            }
            place_t place = {number, 0, slot};
            walk_block(fsck, &walk, &inode->block[slot], place, depth, index);
            index += span;
        }
        if (walk.failed)
        {
            return false;
        }
    }
    if (walk.bad > 0)
    {
        return true; // the counts cannot be right
    }

    if (inode->blocks != walk.used * sectors_per_block &&
        fix_safe(fsck, "Inode %u: the block count is %u, but it uses %llu", (unsigned)number,
                 (unsigned)inode->blocks, (unsigned long long)(walk.used * sectors_per_block)))
    {
        inode->blocks = (uint32_t)(walk.used * sectors_per_block);
    }
    if (number == INODE_BAD_BLOCKS)
    {
        return true;
    }
    if (type == MODE_FILE)
    {
        check_file_size(fsck, inode, &walk);
    }
    else if (type == MODE_DIR)
    {
        check_dir_size(fsck, inode, &walk);
    }
    else if (type == MODE_SYMLINK && !short_link &&
             (inode->size >= fsck->block_size || walk.end != 1) &&
             fix(fsck, "Inode %u: the symbolic link has a bad length", (unsigned)number))
    {
        clear_inode(inode);
    }
    return !walk.failed;
}

/**
 * true if an inode can have its file type. a pipe, a socket and a device
 * have no data; a device has its number in the first two block numbers. a
 * symbolic link has no block if its target fits in the inode.
 */
static bool type_is_valid(const fsck_t *fsck, const disk_inode_t *inode)
{
    switch (inode->mode & MODE_TYPE)
    {
    case MODE_DIR:
    case MODE_FILE:
        return true;
    case MODE_SYMLINK:
        return inode->size >= sizeof(inode->block) || inode->blocks == 0 ||
               inode->file_acl != 0 || !has_one_block(fsck, inode);
    case MODE_FIFO:
    case MODE_CHAR:
    case MODE_BLOCK:
    case MODE_SOCKET:
        break;
    default:
        return false;
    }
    for (uint32_t slot = 2; slot < SLOTS; slot++)
    {
        if (inode->block[slot] != 0)
        {
            return false;
        }
    }
    return true;
}

/** the root must be a directory, or nothing can be found. */
static void check_root(fsck_t *fsck, disk_inode_t *inode)
{
    if ((inode->mode & MODE_TYPE) == MODE_DIR && inode->links_count != 0)
    {
        return;
    }
    if (fix(fsck, "Inode %u: the root is not a directory", INODE_ROOT))
    {
        // if its blocks are not those of a directory, pass 2 empties them
        inode->mode = MODE_DIR | 0755;
        inode->links_count = 2;
        inode->dtime = 0;
    }
}

/**
 * check an inode with the link count 0.
 * @return true if a repair put it in use again.
 */
static bool check_unlinked(fsck_t *fsck, uint32_t number, disk_inode_t *inode)
{
    if (inode->mode == 0 || inode->dtime != 0)
    {
        return false;
    }
    // a kernel writes the count and the deletion time together, so this is
    // not a deleted file: the count is damaged
    if (!fix_safe(fsck, "Inode %u: the link count is 0, but it has no deletion time",
                  (unsigned)number))
    {
        return false;
    }
    if (inode->size == 0 && inode->blocks == 0)
    {
        clear_inode(inode);
        return false;
    }
    inode->links_count = 1; // pass 4 counts the names
    return true;
}

/** check one inode of the table. a repair changes it. */
static bool check_inode(fsck_t *fsck, uint32_t number, disk_inode_t *inode, late_list_t *late)
{
    bool reserved = number < fsck->first_inode && number != INODE_ROOT;
    if (reserved)
    {
        map_set(fsck->used_inodes, number);
        // most of the reserved inodes are empty. the list of bad blocks has
        // no link and no mode
        if (number == INODE_BAD_BLOCKS || inode->links_count != 0)
        {
            return check_blocks(fsck, number, inode, late);
        }
        return true;
    }
    if (number == INODE_ROOT)
    {
        check_root(fsck, inode);
    }
    if (inode->links_count == 0 && !check_unlinked(fsck, number, inode))
    {
        return true; // free, or deleted: pass 5 sees what it still holds
    }

    map_set(fsck->used_inodes, number);
    fsck->links[number] = inode->links_count;
    if (!type_is_valid(fsck, inode))
    {
        if (!fix(fsck, "Inode %u: the mode 0%o is not valid", (unsigned)number,
                 (unsigned)inode->mode))
        {
            return true;
        }
        if (inode->blocks == 0)
        {
            clear_inode(inode);
            return true;
        }
        // it has data, so it becomes a file that only its owner can use
        inode->mode = MODE_FILE | 0600;
    }
    fsck->modes[number] = inode->mode & MODE_TYPE;
    if (inode->dtime != 0 &&
        fix_safe(fsck, "Inode %u: it is in use, but has a deletion time", (unsigned)number))
    {
        inode->dtime = 0;
    }
    return check_blocks(fsck, number, inode, late);
}

/**
 * check the part of an inode after the first 128 bytes. its first field is
 * the size of the fields in it; Linux does not open a file with a bad one.
 * @return true if a repair changed it.
 */
static bool check_extra_part(fsck_t *fsck, uint32_t number, uint8_t *extra)
{
    uint32_t room = fsck->inode_size - (uint32_t)sizeof(disk_inode_t);
    uint16_t size;
    if (room == 0 || !map_get(fsck->used_inodes, number) || number < fsck->first_inode)
    {
        return false;
    }
    memcpy(&size, extra, sizeof(size));
    if (size == 0 || (size >= 4 && size <= room && size % 4u == 0) ||
        !fix(fsck, "Inode %u: the size of its extra fields is %u", (unsigned)number,
             (unsigned)size))
    {
        return false;
    }
    memset(extra, 0, room);
    return true;
}

/** check the inodes of one block of the inode table. */
static bool check_table_block(fsck_t *fsck, uint32_t block, uint32_t first, uint32_t count,
                              late_list_t *late)
{
    uint8_t *table = malloc(fsck->block_size);
    if (!table)
    {
        return failed(fsck, "out of memory");
    }
    bool ok = read_block(fsck, block, table);
    bool changed = false;
    for (uint32_t i = 0; i < count && ok; i++)
    {
        disk_inode_t *inode = (disk_inode_t *)(table + i * fsck->inode_size);
        disk_inode_t before = *inode;
        ok = check_inode(fsck, first + i, inode, late);
        changed |= memcmp(&before, inode, sizeof(before)) != 0;
        changed |= ok && check_extra_part(fsck, first + i, (uint8_t *)(inode + 1));
    }
    if (changed && ok)
    {
        ok = write_block(fsck, block, table);
    }
    free(table);
    return ok;
}

/** give a file its own copy of a block that something else uses too. */
static bool copy_block(fsck_t *fsck, const late_repair_t *item)
{
    const place_t *place = &item->place;
    disk_inode_t inode;
    uint8_t *data = malloc(fsck->block_size);
    uint32_t *numbers = malloc(fsck->block_size);
    uint32_t copy = 0;
    bool ok = (data && numbers) || failed(fsck, "out of memory");
    ok = ok && read_inode(fsck, place->inode, &inode) && read_block(fsck, item->block, data) &&
         (place->block == 0 || read_block(fsck, place->block, numbers));
    uint32_t *number = place->block ? &numbers[place->index] : &inode.block[place->index];
    // the repair of the rest of the inode can have removed the number
    if (ok && *number == item->block)
    {
        // the copy is on the disk before something points to it
        ok = take_block(fsck, &copy) && write_block(fsck, copy, data);
        *number = copy;
        ok = ok && (place->block ? write_block(fsck, place->block, numbers)
                                 : write_inode(fsck, place->inode, &inode));
    }
    free(data);
    free(numbers);
    return ok;
}

bool check_inodes(fsck_t *fsck)
{
    claim_groups(fsck);

    late_list_t late = {0};
    uint32_t per_block = fsck->block_size / fsck->inode_size;
    uint32_t per_group = fsck->super.inodes_per_group;
    bool ok = true;
    for (uint32_t index = 0; index < fsck->super.inodes_count && ok;)
    {
        uint32_t slot = index % per_group;
        uint32_t count = per_group - slot < per_block ? per_group - slot : per_block;
        uint32_t block = fsck->groups[index / per_group].inode_table + slot / per_block;
        ok = check_table_block(fsck, block, index + 1u, count, &late);
        index += count;
    }
    for (uint32_t i = 0; i < late.count && ok; i++)
    {
        const late_repair_t *item = &late.items[i];
        ok = item->block ? copy_block(fsck, item) : fill_dir(fsck, item->place.inode, item->end);
    }
    free(late.items);
    return ok;
}
