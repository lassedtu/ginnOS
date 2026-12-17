/**
 * @file repair.c
 * @brief fsck.ext2: the changes of a volume that the repairs are made of.
 */

#include "repair.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LOST_FOUND "lost+found"
#define DOT_LENGTH 12u // of the entry "."

/** where an inode is. */
static void find_inode(const fsck_t *fsck, uint32_t number, uint32_t *block, uint32_t *offset)
{
    uint32_t index = number - 1u;
    uint32_t per_block = fsck->block_size / fsck->inode_size;
    uint32_t slot = index % fsck->super.inodes_per_group;
    *block = fsck->groups[index / fsck->super.inodes_per_group].inode_table + slot / per_block;
    *offset = (slot % per_block) * fsck->inode_size;
}

bool read_inode(fsck_t *fsck, uint32_t number, disk_inode_t *inode)
{
    uint32_t block;
    uint32_t offset;
    find_inode(fsck, number, &block, &offset);
    uint8_t *data = malloc(fsck->block_size);
    if (!data)
    {
        return failed(fsck, "out of memory");
    }
    bool ok = read_block(fsck, block, data);
    if (ok)
    {
        memcpy(inode, data + offset, sizeof(*inode));
    }
    free(data);
    return ok;
}

bool write_inode(fsck_t *fsck, uint32_t number, const disk_inode_t *inode)
{
    uint32_t block;
    uint32_t offset;
    find_inode(fsck, number, &block, &offset);
    uint8_t *data = malloc(fsck->block_size);
    if (!data)
    {
        return failed(fsck, "out of memory");
    }
    bool ok = read_block(fsck, block, data);
    if (ok)
    {
        memcpy(data + offset, inode, sizeof(*inode));
        ok = write_block(fsck, block, data);
    }
    free(data);
    return ok;
}

void clear_inode(disk_inode_t *inode)
{
    memset(inode, 0, sizeof(*inode));
    inode->dtime = (uint32_t)time(NULL);
}

bool take_block(fsck_t *fsck, uint32_t *block)
{
    for (uint32_t b = fsck->super.first_data_block + 1u; b < fsck->super.blocks_count; b++)
    {
        if (!map_get(fsck->used_blocks, b))
        {
            map_set(fsck->used_blocks, b);
            *block = b;
            return true;
        }
    }
    return failed(fsck, "the repair needs a free block, but the file system is full");
}

static bool take_inode(fsck_t *fsck, uint32_t *number)
{
    for (uint32_t i = fsck->first_inode; i <= fsck->super.inodes_count; i++)
    {
        if (!map_get(fsck->used_inodes, i))
        {
            map_set(fsck->used_inodes, i);
            *number = i;
            return true;
        }
    }
    return failed(fsck, "the repair needs a free inode, but the file system is full");
}

bool add_dir_block(fsck_t *fsck, uint32_t dir, uint32_t index, uint32_t block)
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

/** the bytes that an entry with a name needs. */
static uint32_t entry_size(uint32_t name_length)
{
    return ((uint32_t)sizeof(disk_dirent_t) + name_length + 3u) & ~3u;
}

void make_dots(const fsck_t *fsck, uint8_t *data, uint32_t length, uint32_t dir, uint32_t parent)
{
    uint8_t type = entry_type(fsck, MODE_DIR);
    disk_dirent_t *dot = (disk_dirent_t *)data;
    *dot = (disk_dirent_t){
        .inode = dir, .rec_len = DOT_LENGTH, .name_len = 1, .file_type = type};
    memcpy(dot + 1, ".\0\0\0", 4);
    disk_dirent_t *dotdot = (disk_dirent_t *)(data + DOT_LENGTH);
    *dotdot = (disk_dirent_t){.inode = parent,
                              .rec_len = (uint16_t)(length - DOT_LENGTH),
                              .name_len = 2,
                              .file_type = type};
    memcpy(dotdot + 1, "..\0\0", 4);
}

/** write the first data of a new block of a directory. */
static bool write_empty_dir_block(fsck_t *fsck, uint32_t dir, uint32_t index, uint32_t block)
{
    uint8_t *data = calloc(1, fsck->block_size);
    if (!data)
    {
        return failed(fsck, "out of memory");
    }
    if (index == 0)
    {
        // pass 3 corrects the parent
        make_dots(fsck, data, fsck->block_size, dir, INODE_ROOT);
    }
    else
    {
        ((disk_dirent_t *)data)->rec_len = (uint16_t)fsck->block_size;
    }
    bool ok = write_block(fsck, block, data);
    free(data);
    return ok;
}

// the state of fill_dir
typedef struct
{
    uint32_t dir;
    uint32_t end;
    uint32_t added; // blocks, with the indirect blocks
} fill_t;

/**
 * fill the holes under one block number.
 * @param number the block number; gets the new block if it is 0.
 * @param depth 0 for a data block, 1 to 3 for an indirect block.
 * @param index the first data block under it.
 */
static bool fill_holes(fsck_t *fsck, fill_t *fill, uint32_t *number, uint32_t depth,
                       uint64_t index)
{
    if (index >= fill->end || (depth == 0 && *number != 0))
    {
        return true;
    }
    bool is_new = *number == 0;
    if (is_new)
    {
        if (!take_block(fsck, number))
        {
            return false;
        }
        fill->added++;
    }
    if (depth == 0)
    {
        return write_empty_dir_block(fsck, fill->dir, (uint32_t)index, *number) &&
               add_dir_block(fsck, fill->dir, (uint32_t)index, *number);
    }

    uint32_t count = fsck->block_size / (uint32_t)sizeof(uint32_t);
    uint64_t span = 1;
    for (uint32_t i = 1; i < depth; i++)
    {
        span *= count;
    }
    uint32_t *numbers = calloc(1, fsck->block_size);
    if (!numbers)
    {
        return failed(fsck, "out of memory");
    }
    bool ok = is_new || read_block(fsck, *number, numbers);
    for (uint32_t i = 0; i < count && ok; i++)
    {
        ok = fill_holes(fsck, fill, &numbers[i], depth - 1u, index + i * span);
    }
    ok = ok && write_block(fsck, *number, numbers);
    free(numbers);
    return ok;
}

bool fill_dir(fsck_t *fsck, uint32_t dir, uint32_t end)
{
    disk_inode_t inode;
    if (!read_inode(fsck, dir, &inode))
    {
        return false;
    }
    fill_t fill = {.dir = dir, .end = end};
    uint64_t index = 0;
    uint64_t span = 1;
    for (uint32_t slot = 0; slot < SLOTS; slot++)
    {
        uint32_t depth = slot < DIRECT_BLOCKS ? 0 : slot - DIRECT_BLOCKS + 1u;
        if (depth > 0)
        {
            span *= fsck->block_size / sizeof(uint32_t);
        }
        if (!fill_holes(fsck, &fill, &inode.block[slot], depth, index))
        {
            return false;
        }
        index += span;
    }
    inode.flags &= ~FLAG_INDEX; // a hash tree does not have the new blocks
    inode.size = end * fsck->block_size;
    inode.blocks += fill.added * (fsck->block_size / 512u);
    return write_inode(fsck, dir, &inode);
}

uint8_t entry_type(const fsck_t *fsck, uint16_t mode)
{
    if (!(fsck->super.feature_incompat & INCOMPAT_FILETYPE))
    {
        return 0;
    }
    switch (mode)
    {
    case MODE_FILE:
        return 1;
    case MODE_DIR:
        return 2;
    case MODE_CHAR:
        return 3;
    case MODE_BLOCK:
        return 4;
    case MODE_FIFO:
        return 5;
    case MODE_SOCKET:
        return 6;
    case MODE_SYMLINK:
        return 7;
    default:
        return 0;
    }
}

typedef enum
{
    EDIT_NEXT,  // go on with the next entry
    EDIT_FOUND, // end, without a change
    EDIT_WRITE, // end, and write the block
} edit_t;

// what the functions for edit_dir look for, and what they give back
typedef struct
{
    const char *name;
    uint32_t inode;
    uint8_t type;
} edit_args_t;

typedef edit_t (*edit_fn_t)(disk_dirent_t *entry, edit_args_t *args);

/**
 * call a function for each entry of a directory until it ends the walk.
 * @param found gets true if the function ended it.
 */
static bool edit_dir(fsck_t *fsck, uint32_t dir, edit_fn_t edit, edit_args_t *args, bool *found)
{
    *found = false;
    uint8_t *data = malloc(fsck->block_size);
    if (!data)
    {
        return failed(fsck, "out of memory");
    }
    bool ok = true;
    for (uint32_t i = 0; i < fsck->dir_block_count && ok && !*found; i++)
    {
        if (fsck->dir_blocks[i].dir != dir)
        {
            continue;
        }
        ok = read_block(fsck, fsck->dir_blocks[i].block, data);
        edit_t result = EDIT_NEXT;
        for (uint32_t offset = 0; ok && offset < fsck->block_size && result == EDIT_NEXT;)
        {
            disk_dirent_t *entry = (disk_dirent_t *)(data + offset);
            uint32_t left = fsck->block_size - offset;
            if (left < sizeof(*entry) || entry->rec_len < entry_size(entry->name_len) ||
                entry->rec_len > left)
            {
                break; // pass 2 reported it
            }
            offset += entry->rec_len;
            result = edit(entry, args);
        }
        if (result == EDIT_WRITE)
        {
            ok = write_block(fsck, fsck->dir_blocks[i].block, data);
        }
        *found = result != EDIT_NEXT;
    }
    free(data);
    return ok;
}

static bool has_name(const disk_dirent_t *entry, const char *name)
{
    return entry->name_len == strlen(name) && memcmp(entry + 1, name, entry->name_len) == 0;
}

static edit_t find_name(disk_dirent_t *entry, edit_args_t *args)
{
    if (entry->inode == 0 || !has_name(entry, args->name))
    {
        return EDIT_NEXT;
    }
    args->inode = entry->inode;
    return EDIT_FOUND;
}

static edit_t point_dotdot(disk_dirent_t *entry, edit_args_t *args)
{
    if (!has_name(entry, ".."))
    {
        return EDIT_NEXT;
    }
    entry->inode = args->inode;
    return EDIT_WRITE;
}

static edit_t remove_inode(disk_dirent_t *entry, edit_args_t *args)
{
    if (entry->inode != args->inode || has_name(entry, ".") || has_name(entry, ".."))
    {
        return EDIT_NEXT;
    }
    entry->inode = 0;
    return EDIT_WRITE;
}

/** put a new entry in the space after the name of another one. */
static edit_t insert_name(disk_dirent_t *entry, edit_args_t *args)
{
    uint32_t length = (uint32_t)strlen(args->name);
    uint32_t used = entry->inode ? entry_size(entry->name_len) : 0;
    if (entry->rec_len - used < entry_size(length))
    {
        return EDIT_NEXT;
    }
    disk_dirent_t *space = (disk_dirent_t *)((uint8_t *)entry + used);
    uint16_t rest = (uint16_t)(entry->rec_len - used);
    if (used > 0)
    {
        entry->rec_len = (uint16_t)used;
    }
    *space = (disk_dirent_t){.inode = args->inode,
                             .rec_len = rest,
                             .name_len = (uint8_t)length,
                             .file_type = args->type};
    memcpy(space + 1, args->name, length);
    return EDIT_WRITE;
}

bool set_parent(fsck_t *fsck, uint32_t dir, uint32_t parent)
{
    edit_args_t args = {.inode = parent};
    bool found;
    return edit_dir(fsck, dir, point_dotdot, &args, &found);
}

bool remove_child(fsck_t *fsck, uint32_t dir, uint32_t child)
{
    edit_args_t args = {.inode = child};
    bool found;
    return edit_dir(fsck, dir, remove_inode, &args, &found);
}

static bool add_name(fsck_t *fsck, uint32_t dir, const char *name, uint32_t inode, uint16_t mode)
{
    edit_args_t args = {.name = name, .inode = inode, .type = entry_type(fsck, mode)};
    bool found;
    if (!edit_dir(fsck, dir, insert_name, &args, &found))
    {
        return false;
    }
    disk_inode_t dir_inode;
    if (!read_inode(fsck, dir, &dir_inode))
    {
        return false;
    }
    if (!found)
    {
        // no space: one block more, which is empty
        if (!fill_dir(fsck, dir, dir_inode.size / fsck->block_size + 1u) ||
            !edit_dir(fsck, dir, insert_name, &args, &found) ||
            !read_inode(fsck, dir, &dir_inode))
        {
            return false;
        }
    }
    if (dir_inode.flags & FLAG_INDEX)
    {
        // the hash tree does not have the new name
        dir_inode.flags &= ~FLAG_INDEX;
        return write_inode(fsck, dir, &dir_inode);
    }
    return true;
}

/** add to the link count of an inode. */
static bool add_link(fsck_t *fsck, uint32_t number)
{
    disk_inode_t inode;
    if (!read_inode(fsck, number, &inode))
    {
        return false;
    }
    inode.links_count++;
    return write_inode(fsck, number, &inode);
}

/** find /lost+found, or make it. @param dir gets its inode. */
static bool find_lost_found(fsck_t *fsck, uint32_t *dir)
{
    edit_args_t args = {.name = LOST_FOUND};
    bool found;
    if (!edit_dir(fsck, INODE_ROOT, find_name, &args, &found))
    {
        return false;
    }
    if (found && args.inode <= fsck->super.inodes_count && fsck->modes[args.inode] == MODE_DIR)
    {
        *dir = args.inode;
        return true;
    }
    if (found)
    {
        return failed(fsck, "/" LOST_FOUND " is not a directory: rename it");
    }

    uint32_t now = (uint32_t)time(NULL);
    disk_inode_t inode = {
        .mode = MODE_DIR | 0700, .links_count = 2, .atime = now, .ctime = now, .mtime = now};
    if (!take_inode(fsck, dir) || !write_inode(fsck, *dir, &inode) || !fill_dir(fsck, *dir, 1))
    {
        return false;
    }
    fsck->modes[*dir] = MODE_DIR;
    return add_name(fsck, INODE_ROOT, LOST_FOUND, *dir, MODE_DIR) && add_link(fsck, INODE_ROOT);
}

bool rescue_inode(fsck_t *fsck, uint32_t number)
{
    uint32_t dir = 0;
    if (!find_lost_found(fsck, &dir))
    {
        return false;
    }

    // an older file can have the name
    char name[32];
    snprintf(name, sizeof(name), "#%u", (unsigned)number);
    bool taken = true;
    for (uint32_t copy = 1; taken; copy++)
    {
        edit_args_t args = {.name = name};
        if (!edit_dir(fsck, dir, find_name, &args, &taken))
        {
            return false;
        }
        if (taken)
        {
            snprintf(name, sizeof(name), "#%u.%u", (unsigned)number, (unsigned)copy);
        }
    }

    if (!add_name(fsck, dir, name, number, fsck->modes[number]))
    {
        return false;
    }
    if (fsck->modes[number] == MODE_DIR)
    {
        return set_parent(fsck, number, dir) && add_link(fsck, dir);
    }
    return true;
}
