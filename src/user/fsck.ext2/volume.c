/**
 * @file volume.c
 * @brief fsck.ext2: open a volume, and read and write its blocks.
 */

#include "repair.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define KNOWN_COMPAT                                                                       \
    (COMPAT_JOURNAL | COMPAT_EXT_ATTR | COMPAT_RESIZE_INODE | COMPAT_DIR_INDEX)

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

static bool write_bytes(fsck_t *fsck, uint64_t offset, const void *buffer, size_t size)
{
    size_t done = 0;
    while (done < size)
    {
        ssize_t n = pwrite(fsck->fd, (const uint8_t *)buffer + done, size - done,
                           (off_t)(offset + done));
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            return failed(fsck, "cannot write at byte %llu: %s",
                          (unsigned long long)(offset + done),
                          n < 0 ? strerror(errno) : "write error");
        }
        done += (size_t)n;
    }
    return true;
}

bool write_block(fsck_t *fsck, uint32_t block, const void *buffer)
{
    return write_bytes(fsck, (uint64_t)block * fsck->block_size, buffer, fsck->block_size);
}

bool write_super(fsck_t *fsck)
{
    // only the fields that a repair changes: super can have other values
    // than the disk for revision 0
    disk_superblock_t *disk = (disk_superblock_t *)fsck->super_block;
    disk->free_blocks_count = fsck->super.free_blocks_count;
    disk->free_inodes_count = fsck->super.free_inodes_count;
    disk->state = fsck->super.state;
    disk->mnt_count = fsck->super.mnt_count;
    disk->lastcheck = fsck->super.lastcheck;
    disk->wtime = (uint32_t)time(NULL);
    disk->block_group_nr = 0;
    return write_bytes(fsck, SUPERBLOCK_OFFSET, fsck->super_block, SUPERBLOCK_SIZE);
}

bool write_groups(fsck_t *fsck)
{
    uint64_t offset = (uint64_t)(fsck->super.first_data_block + 1u) * fsck->block_size;
    return write_bytes(fsck, offset, fsck->groups, fsck->group_count * sizeof(*fsck->groups));
}

bool flush_volume(fsck_t *fsck)
{
    return fsync(fsck->fd) == 0 || failed(fsck, "cannot flush the writes: %s", strerror(errno));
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
 * @param known gets false if the file system is of a kind that fsck.ext2
 *        must not repair. it stays the same for a superblock that is damaged.
 */
static bool check_super(fsck_t *fsck, bool *known)
{
    disk_superblock_t *sb = &fsck->super;
    if (sb->magic != SUPERBLOCK_MAGIC)
    {
        return failed(fsck, "this is not an ext2 file system");
    }
    if (sb->rev_level > 1)
    {
        *known = false;
        return failed(fsck, "the file system has the unknown revision %u",
                      (unsigned)sb->rev_level);
    }
    if (sb->rev_level == 0)
    {
        // these fields are not used in revision 0
        sb->inode_size = sizeof(disk_inode_t);
        sb->first_ino = FIRST_INODE;
        sb->feature_compat = sb->feature_incompat = sb->feature_ro_compat = 0;
    }
    if ((sb->feature_compat & ~KNOWN_COMPAT) || (sb->feature_incompat & ~INCOMPAT_FILETYPE) ||
        (sb->feature_ro_compat & ~(RO_COMPAT_SPARSE | RO_COMPAT_LARGE)))
    {
        // the copy in group 1 can have fewer features: a journal that must
        // be replayed is only marked in the first superblock
        *known = false;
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
        // a field in revision 1, but mke2fs always writes the same value. with
        // a wrong one, good files look like reserved inodes
        fsck->first_inode != FIRST_INODE || fsck->first_inode > sb->inodes_per_group)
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

bool group_has_super(const fsck_t *fsck, uint32_t group)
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

uint32_t descriptor_blocks(const fsck_t *fsck)
{
    uint32_t per_block = fsck->block_size / (uint32_t)sizeof(disk_group_t);
    uint32_t blocks = (fsck->group_count + per_block - 1u) / per_block;
    if (fsck->super.feature_compat & COMPAT_RESIZE_INODE)
    {
        blocks += fsck->super.reserved_gdt_blocks;
    }
    return blocks;
}

uint32_t table_blocks(const fsck_t *fsck)
{
    uint32_t per_block = fsck->block_size / fsck->inode_size;
    return (fsck->super.inodes_per_group + per_block - 1u) / per_block;
}

/**
 * check that the bitmaps and the inode table of a group are in the group,
 * and do not share blocks. with a wrong table, good inodes look damaged,
 * and a repair would destroy them.
 */
static bool check_group(fsck_t *fsck, uint32_t group)
{
    const disk_group_t *g = &fsck->groups[group];
    uint32_t first = group_start(fsck, group);
    uint32_t end = first + group_blocks(fsck, group);
    if (group_has_super(fsck, group))
    {
        first += 1u + descriptor_blocks(fsck);
    }
    uint32_t table = table_blocks(fsck);
    uint32_t table_end = g->inode_table + table;
    bool inside = g->block_bitmap >= first && g->block_bitmap < end &&
                  g->inode_bitmap >= first && g->inode_bitmap < end &&
                  g->inode_table >= first && g->inode_table < end && end - g->inode_table >= table;
    bool apart = g->block_bitmap != g->inode_bitmap &&
                 (g->block_bitmap < g->inode_table || g->block_bitmap >= table_end) &&
                 (g->inode_bitmap < g->inode_table || g->inode_bitmap >= table_end);
    return (inside && apart) ||
           failed(fsck, "the descriptor of group %u is damaged", (unsigned)group);
}

/**
 * read and check a superblock, and the group descriptors after it.
 * @param offset the byte offset of the superblock.
 * @param descriptors the block of the descriptors, or 0 for the block after
 *        the first superblock.
 */
static bool load(fsck_t *fsck, uint64_t offset, uint32_t descriptors, bool *known)
{
    if (!read_bytes(fsck, offset, fsck->super_block, SUPERBLOCK_SIZE))
    {
        *known = false; // not damage: the device does not work
        return false;
    }
    memcpy(&fsck->super, fsck->super_block, sizeof(fsck->super));
    if (!check_super(fsck, known))
    {
        return false;
    }

    free(fsck->groups);
    fsck->groups = calloc(fsck->group_count, sizeof(*fsck->groups));
    if (!fsck->groups)
    {
        *known = false;
        return failed(fsck, "out of memory");
    }
    uint32_t block = descriptors ? descriptors : fsck->super.first_data_block + 1u;
    if (!read_bytes(fsck, (uint64_t)block * fsck->block_size, fsck->groups,
                    fsck->group_count * sizeof(*fsck->groups)))
    {
        *known = false;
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

/**
 * find the copy of the superblock in group 1. the block size is not known,
 * so each one is tried, with the group size that mke2fs gives it.
 * @param copy a volume with only its file descriptor set.
 */
static bool load_copy(fsck_t *copy)
{
    off_t size = lseek(copy->fd, 0, SEEK_END);
    for (uint32_t log = 0; log <= 2; log++)
    {
        uint32_t block_size = 1024u << log;
        uint32_t block = block_size * 8u + (log == 0 ? 1u : 0u);
        uint64_t offset = (uint64_t)block * block_size;
        if (size < 0 || offset + SUPERBLOCK_SIZE > (uint64_t)size)
        {
            return false;
        }
        disk_superblock_t found;
        if (!read_bytes(copy, offset, &found, sizeof(found)))
        {
            return false;
        }
        bool known = true;
        if (found.magic == SUPERBLOCK_MAGIC && found.log_block_size == log &&
            (found.rev_level == 0 || found.block_group_nr == 1) &&
            load(copy, offset, block + 1u, &known))
        {
            return true;
        }
    }
    return false;
}

/**
 * true if two copies of the superblock and the descriptors have all
 * structures at the same places. the counts and the state can differ: the
 * kernel writes them only in group 0. the same is true for some features.
 */
static bool same_layout(const fsck_t *a, const fsck_t *b)
{
    const disk_superblock_t *x = &a->super;
    const disk_superblock_t *y = &b->super;
    if (x->inodes_count != y->inodes_count || x->blocks_count != y->blocks_count ||
        x->log_block_size != y->log_block_size || x->blocks_per_group != y->blocks_per_group ||
        x->inodes_per_group != y->inodes_per_group || x->rev_level != y->rev_level ||
        x->first_ino != y->first_ino || x->inode_size != y->inode_size ||
        x->feature_incompat != y->feature_incompat ||
        ((x->feature_ro_compat ^ y->feature_ro_compat) & RO_COMPAT_SPARSE) ||
        ((x->feature_compat ^ y->feature_compat) & COMPAT_RESIZE_INODE) ||
        x->reserved_gdt_blocks != y->reserved_gdt_blocks)
    {
        return false;
    }
    for (uint32_t group = 0; group < a->group_count; group++)
    {
        const disk_group_t *g = &a->groups[group];
        const disk_group_t *h = &b->groups[group];
        if (g->block_bitmap != h->block_bitmap || g->inode_bitmap != h->inode_bitmap ||
            g->inode_table != h->inode_table)
        {
            return false;
        }
    }
    return true;
}

/**
 * check that the root directory is where the first group descriptor says.
 * a small volume has no copy of the descriptors. if its inode table is at
 * another place, a repair would destroy every file.
 */
static bool check_root_place(fsck_t *fsck)
{
    disk_inode_t root;
    if (!read_inode(fsck, INODE_ROOT, &root))
    {
        return false;
    }
    return (root.mode & MODE_TYPE) == MODE_DIR ||
           failed(fsck, "the root directory is not found, and there is no copy of the group "
                        "descriptors");
}

bool fsck_open(fsck_t *fsck, const char *path, fsck_mode_t mode, FILE *out)
{
    memset(fsck, 0, sizeof(*fsck));
    fsck->name = path;
    fsck->out = out;
    fsck->mode = mode;
    fsck->fd = open(path, mode == FSCK_CHECK ? O_RDONLY : O_RDWR);
    if (fsck->fd < 0)
    {
        return failed(fsck, "%s", strerror(errno));
    }
    bool known = true;
    bool good = load(fsck, SUPERBLOCK_OFFSET, 0, &known);
    if (!known)
    {
        return false;
    }

    // only mke2fs and resize2fs write the copy, so when the two differ, the
    // copy is the good one
    fsck_t copy = {.fd = fsck->fd};
    bool has_copy = load_copy(&copy);
    if (!has_copy || (good && same_layout(fsck, &copy)))
    {
        free(copy.groups);
        return good && (has_copy || check_root_place(fsck));
    }
    free(fsck->groups);
    copy.name = fsck->name;
    copy.out = fsck->out;
    copy.mode = fsck->mode;
    copy.from_backup = true;
    *fsck = copy;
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
