/**
 * @file dirs.c
 * @brief fsck.ext2, passes 2 and 3: the entries of the directories, and
 *        the way from each directory up to the root.
 */

#include "repair.h"

#include <stdlib.h>
#include <string.h>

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
 * @return true if a repair changed the entry.
 */
static bool check_target(fsck_t *fsck, uint32_t dir, disk_dirent_t *entry, const char *name,
                         bool child)
{
    uint32_t inode = entry->inode;
    uint32_t replacement = child ? 0 : INODE_ROOT; // pass 3 corrects a ".."
    bool reserved = inode < fsck->first_inode && inode != INODE_ROOT;
    if (inode > fsck->super.inodes_count || reserved)
    {
        if (fix(fsck, "Directory %u: \"%s\" has the bad inode number %u", (unsigned)dir, name,
                (unsigned)inode))
        {
            entry->inode = replacement;
            return true;
        }
        return false;
    }
    if (!map_get(fsck->used_inodes, inode))
    {
        if (fix_safe(fsck, "Directory %u: \"%s\" points to inode %u, which is not in use",
                     (unsigned)dir, name, (unsigned)inode))
        {
            entry->inode = replacement;
            return true;
        }
        return false;
    }
    fsck->names[inode]++;

    uint16_t mode = fsck->modes[inode];
    if (child && mode == MODE_DIR)
    {
        if (inode != INODE_ROOT && fsck->parents[inode] == 0)
        {
            fsck->parents[inode] = dir;
        }
        else if (fix(fsck, "Directory %u: \"%s\" is a second name for directory %u",
                     (unsigned)dir, name, (unsigned)inode))
        {
            entry->inode = 0;
            return true;
        }
    }

    uint8_t type = entry_type(fsck, mode);
    if (mode != 0 && entry->file_type != type &&
        fix_safe(fsck, "Directory %u: \"%s\" has the wrong file type", (unsigned)dir, name))
    {
        entry->file_type = type;
        return true;
    }
    return false;
}

/**
 * check the length of an entry. the repair makes one entry, without a name,
 * of the rest of the block.
 * @param changed gets true if a repair changed the entry.
 * @return true if the entry can be used.
 */
static bool check_length(fsck_t *fsck, const dir_block_t *where, uint32_t offset,
                         disk_dirent_t *entry, bool *changed)
{
    uint32_t left = fsck->block_size - offset; // a multiple of 4, and 8 or more
    uint32_t after = left - entry->rec_len;
    bool fits = entry->rec_len >= sizeof(*entry) + entry->name_len && entry->rec_len <= left &&
                entry->rec_len % 4u == 0;
    if (fits && (after == 0 || after >= sizeof(*entry)))
    {
        return true;
    }
    if (!fix(fsck, "Directory %u: the entry at byte %u of block %u has a bad length",
             (unsigned)where->dir, (unsigned)offset, (unsigned)where->index))
    {
        return false;
    }
    entry->rec_len = (uint16_t)left;
    if (!fits)
    {
        entry->inode = 0;
        entry->name_len = 0;
        entry->file_type = 0;
    }
    *changed = true;
    return true;
}

/**
 * check the name of an entry.
 * @param special true for the "." and ".." at the start of a directory.
 * @return true if a repair changed the entry.
 */
static bool check_name(fsck_t *fsck, uint32_t dir, disk_dirent_t *entry, const char *text,
                       bool special)
{
    char *name = (char *)(entry + 1);
    bool dots = strcmp(text, ".") == 0 || strcmp(text, "..") == 0;
    bool unusable = entry->name_len == 0 || (dots && !special);
    bool bad_bytes = memchr(name, '/', entry->name_len) || memchr(name, '\0', entry->name_len);
    if ((!unusable && !bad_bytes) ||
        !fix(fsck, "Directory %u: the name \"%s\" is not valid", (unsigned)dir, text))
    {
        return false;
    }
    if (unusable)
    {
        entry->inode = 0; // pass 4 gives the file a name in /lost+found
        return true;
    }
    for (uint32_t i = 0; i < entry->name_len; i++)
    {
        if (name[i] == '/' || name[i] == '\0')
        {
            name[i] = '_';
        }
    }
    return true;
}

/**
 * write new "." and ".." entries. the entries whose space they need are
 * lost; pass 4 finds the files.
 */
static void repair_dots(fsck_t *fsck, uint32_t dir, uint8_t *data)
{
    uint32_t end = 0;
    while (end < 24u) // the size of the two entries
    {
        end += ((const disk_dirent_t *)(data + end))->rec_len;
    }
    if (fsck->block_size - end < sizeof(disk_dirent_t))
    {
        end = fsck->block_size;
    }
    make_dots(fsck, data, end, dir, fsck->dotdots[dir] ? fsck->dotdots[dir] : INODE_ROOT);
}

/**
 * check the entries of one block of a directory.
 * @return true if a repair changed the block.
 */
static bool check_dir_block(fsck_t *fsck, const dir_block_t *where, uint8_t *data)
{
    uint32_t dir = where->dir;
    uint32_t offset = 0;
    uint32_t number = 0;
    bool changed = false;
    bool bad_dots = false;
    for (; offset < fsck->block_size; number++)
    {
        disk_dirent_t *entry = (disk_dirent_t *)(data + offset);
        if (!check_length(fsck, where, offset, entry, &changed))
        {
            return changed;
        }
        offset += entry->rec_len;

        const char *name = (const char *)(entry + 1);
        bool dot = entry->name_len == 1 && name[0] == '.';
        bool dotdot = entry->name_len == 2 && name[0] == '.' && name[1] == '.';
        bool first = where->index == 0 && number == 0;
        bool second = where->index == 0 && number == 1;
        if ((first && (!dot || entry->inode != dir)) || (second && (!dotdot || entry->inode == 0)))
        {
            bad_dots |= fix(fsck, "Directory %u: the entry \"%s\" is missing or wrong",
                            (unsigned)dir, first ? "." : "..");
            if (bad_dots)
            {
                continue;
            }
        }
        if (entry->inode == 0)
        {
            continue;
        }

        bool special = (first && dot) || (second && dotdot);
        char text[256];
        printable(name, entry->name_len, text);
        if (check_name(fsck, dir, entry, text, special))
        {
            changed = true;
            continue;
        }
        if (second && dotdot)
        {
            fsck->dotdots[dir] = entry->inode;
        }
        changed |= check_target(fsck, dir, entry, text, !dot && !dotdot);
    }
    if (where->index == 0 && number == 1)
    {
        bad_dots |= fix(fsck, "Directory %u: the entry \"..\" is missing or wrong", (unsigned)dir);
    }
    if (bad_dots)
    {
        repair_dots(fsck, dir, data);
    }
    return changed || bad_dots;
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
        if (ok && check_dir_block(fsck, &fsck->dir_blocks[i], data))
        {
            ok = write_block(fsck, fsck->dir_blocks[i].block, data);
        }
    }
    free(data);
    return ok;
}

/**
 * go up from a directory, until a directory that an earlier walk came past.
 * a directory without a parent, or of this walk (a circle), has no way to
 * the root.
 * @param seen for each directory: 0, or the number of the walk that came
 *        past it.
 */
static bool walk_up(fsck_t *fsck, uint32_t inode, uint32_t *seen)
{
    uint32_t at = inode;
    while (seen[at] == 0)
    {
        seen[at] = inode;
        uint32_t parent = fsck->parents[at];
        if (parent == 0)
        {
            return !fix_safe(fsck, "Directory %u: it has no name in any directory",
                             (unsigned)at) ||
                   rescue_inode(fsck, at);
        }
        if (seen[parent] == inode)
        {
            // without its name it has no parent, so the next round puts it
            // in /lost+found
            return !fix(fsck, "Directory %u: it is inside itself", (unsigned)at) ||
                   remove_child(fsck, parent, at);
        }
        at = parent;
    }
    return true;
}

bool check_connections(fsck_t *fsck)
{
    uint32_t inodes = fsck->super.inodes_count;
    uint32_t *seen = calloc((size_t)inodes + 1u, sizeof(*seen));
    if (!seen)
    {
        return failed(fsck, "out of memory");
    }
    seen[INODE_ROOT] = INODE_ROOT;
    bool ok = true;
    for (uint32_t inode = 1; inode <= inodes && ok; inode++)
    {
        // a directory that a repair made in this pass has no names yet
        if (fsck->modes[inode] != MODE_DIR || fsck->names[inode] == 0)
        {
            continue;
        }
        uint32_t parent = inode == INODE_ROOT ? INODE_ROOT : fsck->parents[inode];
        if (parent != 0 && fsck->dotdots[inode] != 0 && fsck->dotdots[inode] != parent &&
            fix_safe(fsck, "Directory %u: \"..\" points to inode %u, but the parent is %u",
                     (unsigned)inode, (unsigned)fsck->dotdots[inode], (unsigned)parent))
        {
            ok = set_parent(fsck, inode, parent);
        }
        ok = ok && walk_up(fsck, inode, seen);
    }
    free(seen);
    return ok;
}
