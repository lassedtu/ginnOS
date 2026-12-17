/**
 * @file volume.c
 * @brief fsck.ext2: open a volume, read from it, and report problems.
 */

#include "fsck.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define KNOWN_COMPAT                                                                       \
    (COMPAT_JOURNAL | COMPAT_EXT_ATTR | COMPAT_RESIZE_INODE | COMPAT_DIR_INDEX)

void problem(fsck_t *fsck, const char *format, ...)
{
    fsck->problems++;
    va_list args;
    va_start(args, format);
    vfprintf(fsck->out, format, args);
    va_end(args);
    fputc('\n', fsck->out);
}

bool failed(fsck_t *fsck, const char *format, ...)
{
    fprintf(fsck->out, "fsck.ext2: %s: ", fsck->name);
    va_list args;
    va_start(args, format);
    vfprintf(fsck->out, format, args);
    va_end(args);
    fputc('\n', fsck->out);
    return false;
}

/**
 * read bytes at an offset of the volume. a short read is a failure: the
 * kernel ends a read of a disk early when the disk has an error.
 */
static bool read_bytes(fsck_t *fsck, uint64_t offset, void *buffer, size_t size)
{
    size_t done = 0;
    while (done < size)
    {
        ssize_t n = pread(fsck->fd, (uint8_t *)buffer + done, size - done, (off_t)(offset + done));
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            return failed(fsck, "cannot read at byte %llu: %s", (unsigned long long)(offset + done),
                          n < 0 ? strerror(errno) : "read error or end of the device");
        }
        done += (size_t)n;
    }
    return true;
}

bool read_block(fsck_t *fsck, uint32_t block, void *buffer)
{
    return read_bytes(fsck, (uint64_t)block * fsck->block_size, buffer, fsck->block_size);
}

bool block_in_range(const fsck_t *fsck, uint32_t block)
{
    return block > fsck->super.first_data_block && block < fsck->super.blocks_count;
}

uint32_t group_start(const fsck_t *fsck, uint32_t group)
{
    return fsck->super.first_data_block + group * fsck->super.blocks_per_group;
}

uint32_t group_blocks(const fsck_t *fsck, uint32_t group)
{
    uint32_t left = fsck->super.blocks_count - group_start(fsck, group);
    return left < fsck->super.blocks_per_group ? left : fsck->super.blocks_per_group;
}

/**
 * check the fields of the superblock that the passes need, so that they
 * can use them without another check.
 */
static bool check_super(fsck_t *fsck)
{
    disk_superblock_t *sb = &fsck->super;
    if (sb->magic != SUPERBLOCK_MAGIC)
    {
        return failed(fsck, "this is not an ext2 file system");
    }
    if (sb->rev_level > 1)
    {
        return failed(fsck, "the file system has the unknown revision %u",
                      (unsigned)sb->rev_level);
    }
    if (sb->rev_level == 0)
    {
        // these fields are not used in revision 0
        sb->inode_size = sizeof(disk_inode_t);
        sb->first_ino = FIRST_INODE_REV_0;
        sb->feature_compat = sb->feature_incompat = sb->feature_ro_compat = 0;
    }
    if ((sb->feature_compat & ~KNOWN_COMPAT) || (sb->feature_incompat & ~INCOMPAT_FILETYPE) ||
        (sb->feature_ro_compat & ~(RO_COMPAT_SPARSE | RO_COMPAT_LARGE)))
    {
        return failed(fsck, "the file system has features that fsck.ext2 does not know "
                            "(compat 0x%x, incompat 0x%x, ro_compat 0x%x)",
                      (unsigned)sb->feature_compat, (unsigned)sb->feature_incompat,
                      (unsigned)sb->feature_ro_compat);
    }

    if (sb->log_block_size > 2)
    {
        return failed(fsck, "the superblock is damaged: the block size");
    }
    fsck->block_size = 1024u << sb->log_block_size;
    fsck->inode_size = sb->inode_size;
    fsck->first_inode = sb->first_ino;

    uint32_t bits = fsck->block_size * 8u; // one block holds the bitmap of a group
    if (sb->first_data_block != (fsck->block_size == 1024 ? 1u : 0u) ||
        sb->blocks_count <= sb->first_data_block || sb->blocks_per_group == 0 ||
        sb->blocks_per_group > bits || sb->blocks_per_group % 8u != 0 ||
        // ext2 has no fragments: they are as large as the blocks
        sb->log_frag_size != sb->log_block_size || sb->frags_per_group != sb->blocks_per_group ||
        sb->reserved_blocks_count > sb->blocks_count / 2u)
    {
        return failed(fsck, "the superblock is damaged: the block counts");
    }
    if (fsck->inode_size < sizeof(disk_inode_t) || fsck->inode_size > fsck->block_size ||
        (fsck->inode_size & (fsck->inode_size - 1u)) != 0)
    {
        return failed(fsck, "the superblock is damaged: the inode size");
    }

    uint32_t blocks = sb->blocks_count - sb->first_data_block;
    fsck->group_count = (blocks - 1u) / sb->blocks_per_group + 1u;
    if (sb->inodes_per_group == 0 || sb->inodes_per_group > bits ||
        sb->inodes_per_group % 8u != 0 ||
        (uint64_t)sb->inodes_per_group * fsck->group_count != sb->inodes_count ||
        fsck->first_inode < FIRST_INODE_REV_0 || fsck->first_inode > sb->inodes_per_group)
    {
        return failed(fsck, "the superblock is damaged: the inode counts");
    }

    off_t size = lseek(fsck->fd, 0, SEEK_END);
    if (size < 0)
    {
        return failed(fsck, "cannot find the size: %s", strerror(errno));
    }
    if ((uint64_t)size / fsck->block_size < sb->blocks_count)
    {
        return failed(fsck, "the file system has %u blocks, but the device has only %llu",
                      (unsigned)sb->blocks_count,
                      (unsigned long long)((uint64_t)size / fsck->block_size));
    }
    return true;
}

/** check that the bitmaps and the inode table of a group are in the volume. */
static bool check_group(fsck_t *fsck, uint32_t group)
{
    const disk_group_t *g = &fsck->groups[group];
    uint32_t per_block = fsck->block_size / fsck->inode_size;
    uint32_t table = (fsck->super.inodes_per_group + per_block - 1u) / per_block;
    if (!block_in_range(fsck, g->block_bitmap) || !block_in_range(fsck, g->inode_bitmap) ||
        !block_in_range(fsck, g->inode_table) ||
        fsck->super.blocks_count - g->inode_table < table)
    {
        return failed(fsck, "the descriptor of group %u is damaged", (unsigned)group);
    }
    return true;
}

bool fsck_open(fsck_t *fsck, const char *path, FILE *out)
{
    memset(fsck, 0, sizeof(*fsck));
    fsck->name = path;
    fsck->out = out;
    fsck->fd = open(path, O_RDONLY);
    if (fsck->fd < 0)
    {
        return failed(fsck, "%s", strerror(errno));
    }
    if (!read_bytes(fsck, SUPERBLOCK_OFFSET, &fsck->super, sizeof(fsck->super)) ||
        !check_super(fsck))
    {
        return false;
    }

    fsck->groups = calloc(fsck->group_count, sizeof(*fsck->groups));
    if (!fsck->groups)
    {
        return failed(fsck, "out of memory");
    }
    uint64_t offset = (uint64_t)(fsck->super.first_data_block + 1u) * fsck->block_size;
    if (!read_bytes(fsck, offset, fsck->groups, fsck->group_count * sizeof(*fsck->groups)))
    {
        return false;
    }
    for (uint32_t group = 0; group < fsck->group_count; group++)
    {
        if (!check_group(fsck, group))
        {
            return false;
        }
    }
    return true;
}

void fsck_close(fsck_t *fsck)
{
    if (fsck->fd >= 0)
    {
        close(fsck->fd);
    }
    free(fsck->groups);
    free(fsck->used_blocks);
    free(fsck->attr_blocks);
    free(fsck->used_inodes);
    free(fsck->modes);
    free(fsck->links);
    free(fsck->dir_blocks);
    free(fsck->names);
    free(fsck->parents);
    free(fsck->dotdots);
}

/** the memory of the maps. */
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

int fsck_check(fsck_t *fsck)
{
    if (!make_maps(fsck) || !check_inodes(fsck) || !check_dirs(fsck) ||
        !check_connections(fsck) || !check_links(fsck) || !check_counts(fsck))
    {
        return FSCK_FAILED;
    }
    print_usage(fsck);
    if (fsck->problems == 0)
    {
        return FSCK_OK;
    }
    fprintf(fsck->out, "%s: %u problem%s found; nothing was changed\n", fsck->name,
            (unsigned)fsck->problems, fsck->problems == 1 ? "" : "s");
    return FSCK_LEFT;
}
