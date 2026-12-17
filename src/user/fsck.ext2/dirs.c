/**
 * @file dirs.c
 * @brief fsck.ext2, passes 2 and 3: the entries of the directories, and
 *        the way from each directory up to the root.
 */

#include "fsck.h"

#include <stdlib.h>
#include <string.h>

/** the file type of a directory entry for a mode (MODE_*). */
static uint8_t entry_type(uint16_t mode)
{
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

/** copy a name for a message: bytes that are not printable become '?'. */
static const char *printable(const char *name, uint8_t length, char out[256])
{
    for (uint8_t i = 0; i < length; i++)
    {
        unsigned char c = (unsigned char)name[i];
        out[i] = c < 0x20 || c == 0x7F ? '?' : (char)c;
    }
    out[length] = '\0';
    return out;
}

/**
 * check the inode number of an entry, and count the name.
 * @param child true for an entry that is not "." or "..".
 */
static void check_target(fsck_t *fsck, uint32_t dir, const disk_dirent_t *entry, const char *name,
                         bool child)
{
    uint32_t inode = entry->inode;
    bool reserved = inode < fsck->first_inode && inode != INODE_ROOT;
    if (inode > fsck->super.inodes_count || reserved)
    {
        problem(fsck, "Directory %u: \"%s\" has the bad inode number %u", (unsigned)dir, name,
                (unsigned)inode);
        return;
    }
    if (!map_get(fsck->used_inodes, inode))
    {
        problem(fsck, "Directory %u: \"%s\" points to inode %u, which is not in use",
                (unsigned)dir, name, (unsigned)inode);
        return;
    }
    fsck->names[inode]++;

    uint16_t mode = fsck->modes[inode];
    bool has_type = fsck->super.feature_incompat & INCOMPAT_FILETYPE;
    if (mode != 0 && entry->file_type != (has_type ? entry_type(mode) : 0))
    {
        problem(fsck, "Directory %u: \"%s\" has the wrong file type", (unsigned)dir, name);
    }
    if (!child || mode != MODE_DIR)
    {
        return;
    }
    if (inode == INODE_ROOT || fsck->parents[inode] != 0)
    {
        problem(fsck, "Directory %u: \"%s\" is a second name for directory %u", (unsigned)dir,
                name, (unsigned)inode);
        return;
    }
    fsck->parents[inode] = dir;
}

/** check the entries of one block of a directory. */
static void check_dir_block(fsck_t *fsck, const dir_block_t *where, const uint8_t *data)
{
    uint32_t dir = where->dir;
    uint32_t offset = 0;
    uint32_t number = 0;
    for (; offset < fsck->block_size; number++)
    {
        const disk_dirent_t *entry = (const disk_dirent_t *)(data + offset);
        uint32_t left = fsck->block_size - offset;
        // a length is a multiple of 4, so there is always room for the header
        // unless the block ends here
        if (left < sizeof(*entry) || entry->rec_len < sizeof(*entry) + entry->name_len ||
            entry->rec_len > left || entry->rec_len % 4u != 0)
        {
            problem(fsck, "Directory %u: the entry at byte %u of block %u has a bad length",
                    (unsigned)dir, (unsigned)offset, (unsigned)where->index);
            return;
        }
        offset += entry->rec_len;

        const char *name = (const char *)(entry + 1);
        bool dot = entry->name_len == 1 && name[0] == '.';
        bool dotdot = entry->name_len == 2 && name[0] == '.' && name[1] == '.';
        bool first = where->index == 0 && number == 0;
        bool second = where->index == 0 && number == 1;
        if ((first && (!dot || entry->inode != dir)) || (second && (!dotdot || entry->inode == 0)))
        {
            problem(fsck, "Directory %u: the entry \"%s\" is missing or wrong", (unsigned)dir,
                    first ? "." : "..");
        }
        if (entry->inode == 0)
        {
            continue;
        }

        char text[256];
        printable(name, entry->name_len, text);
        if ((dot && !first) || (dotdot && !second) || entry->name_len == 0 ||
            memchr(name, '/', entry->name_len) || memchr(name, '\0', entry->name_len))
        {
            problem(fsck, "Directory %u: the name \"%s\" is not valid", (unsigned)dir, text);
        }
        if (second && dotdot)
        {
            fsck->dotdots[dir] = entry->inode;
        }
        check_target(fsck, dir, entry, text, !dot && !dotdot);
    }
    if (where->index == 0 && number == 1)
    {
        problem(fsck, "Directory %u: the entry \"..\" is missing or wrong", (unsigned)dir);
    }
}

bool check_dirs(fsck_t *fsck)
{
    uint8_t *data = malloc(fsck->block_size);
    if (!data)
    {
        return failed(fsck, "out of memory");
    }
    bool ok = true;
    for (uint32_t i = 0; i < fsck->dir_block_count && ok; i++)
    {
        ok = read_block(fsck, fsck->dir_blocks[i].block, data);
        if (ok)
        {
            check_dir_block(fsck, &fsck->dir_blocks[i], data);
        }
    }
    free(data);
    return ok;
}

bool check_connections(fsck_t *fsck)
{
    uint32_t inodes = fsck->super.inodes_count;
    // for each directory: 0, or the number of the walk that came past it
    uint32_t *seen = calloc((size_t)inodes + 1u, sizeof(*seen));
    if (!seen)
    {
        return failed(fsck, "out of memory");
    }
    seen[INODE_ROOT] = INODE_ROOT;
    for (uint32_t inode = 1; inode <= inodes; inode++)
    {
        if (fsck->modes[inode] != MODE_DIR)
        {
            continue;
        }
        uint32_t parent = inode == INODE_ROOT ? INODE_ROOT : fsck->parents[inode];
        if (parent != 0 && fsck->dotdots[inode] != 0 && fsck->dotdots[inode] != parent)
        {
            problem(fsck, "Directory %u: \"..\" points to inode %u, but the parent is %u",
                    (unsigned)inode, (unsigned)fsck->dotdots[inode], (unsigned)parent);
        }

        // go up until a directory that an earlier walk came past. a directory
        // without a parent, or of this walk (a circle), has no way to the root
        uint32_t at = inode;
        while (seen[at] == 0)
        {
            seen[at] = inode;
            if (fsck->parents[at] == 0)
            {
                problem(fsck, "Directory %u: it has no name in any directory", (unsigned)at);
                break;
            }
            at = fsck->parents[at];
            if (seen[at] == inode)
            {
                problem(fsck, "Directory %u: it is inside itself", (unsigned)at);
                break;
            }
        }
    }
    free(seen);
    return true;
}
