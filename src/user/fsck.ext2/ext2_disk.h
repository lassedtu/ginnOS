#pragma once

/**
 * @file ext2_disk.h
 * @brief the structures of an ext2 volume, as they are on the disk
 *        (little-endian, like every machine that ginnOS runs on).
 */

#include <stdint.h>

#define SUPERBLOCK_OFFSET 1024u
#define SUPERBLOCK_SIZE   1024u
#define SUPERBLOCK_MAGIC  0xEF53u

// the state of the volume (s_state)
#define STATE_VALID 0x0001u // unmounted cleanly; clear while it is mounted
#define STATE_ERROR 0x0002u // the driver found damaged data

#define COMPAT_JOURNAL      0x0004u
#define COMPAT_EXT_ATTR     0x0008u
#define COMPAT_RESIZE_INODE 0x0010u
#define COMPAT_DIR_INDEX    0x0020u
#define INCOMPAT_FILETYPE   0x0002u
#define RO_COMPAT_SPARSE    0x0001u
#define RO_COMPAT_LARGE     0x0002u

#define INODE_BAD_BLOCKS  1u
#define INODE_ROOT        2u
#define INODE_RESIZE      7u
#define FIRST_INODE       11u // the first inode that is not reserved

#define FLAG_INDEX 0x00001000u // a directory with a hash tree
// the flags of an inode (i_flags) that ext2 has. the others belong to ext4
#define FLAGS_KNOWN 0x000390FFu

// the block pointers of an inode
#define DIRECT_BLOCKS 12u
#define SLOT_INDIRECT 12u
#define SLOT_DOUBLE   13u
#define SLOT_TRIPLE   14u
#define SLOTS         15u

// the file type in i_mode
#define MODE_TYPE    0xF000u
#define MODE_FIFO    0x1000u
#define MODE_CHAR    0x2000u
#define MODE_DIR     0x4000u
#define MODE_BLOCK   0x6000u
#define MODE_FILE    0x8000u
#define MODE_SYMLINK 0xA000u
#define MODE_SOCKET  0xC000u

typedef struct
{
    uint32_t inodes_count;
    uint32_t blocks_count;
    uint32_t reserved_blocks_count;
    uint32_t free_blocks_count;
    uint32_t free_inodes_count;
    uint32_t first_data_block; // 1 with blocks of 1 KiB, else 0
    uint32_t log_block_size;   // the block size is 1024 << this
    uint32_t log_frag_size;
    uint32_t blocks_per_group;
    uint32_t frags_per_group;
    uint32_t inodes_per_group;
    uint32_t mtime;
    uint32_t wtime;
    uint16_t mnt_count;
    uint16_t max_mnt_count;
    uint16_t magic;
    uint16_t state; // STATE_*
    uint16_t errors;
    uint16_t minor_rev_level;
    uint32_t lastcheck;
    uint32_t checkinterval;
    uint32_t creator_os;
    uint32_t rev_level;
    uint16_t def_resuid;
    uint16_t def_resgid;
    uint32_t first_ino;  // from here on, revision 1 only
    uint16_t inode_size;
    uint16_t block_group_nr;
    uint32_t feature_compat;
    uint32_t feature_incompat;
    uint32_t feature_ro_compat;
    uint8_t unused[102];
    uint16_t reserved_gdt_blocks; // blocks after the descriptors, kept for a larger volume
} disk_superblock_t;

typedef struct
{
    uint32_t block_bitmap;
    uint32_t inode_bitmap;
    uint32_t inode_table;
    uint16_t free_blocks_count;
    uint16_t free_inodes_count;
    uint16_t used_dirs_count;
    uint8_t unused[14];
} disk_group_t;

typedef struct
{
    uint16_t mode;
    uint16_t uid;
    uint32_t size;
    uint32_t atime;
    uint32_t ctime;
    uint32_t mtime;
    uint32_t dtime;
    uint16_t gid;
    uint16_t links_count;
    uint32_t blocks; // in units of 512 bytes, with the indirect blocks
    uint32_t flags;
    uint32_t osd1;
    uint32_t block[SLOTS];
    uint32_t generation;
    uint32_t file_acl; // the block with the extended attributes, or 0
    uint32_t size_high; // of a regular file
    uint32_t faddr;
    uint8_t osd2[12];
} disk_inode_t;

// the name comes after it, without a zero byte at its end
typedef struct
{
    uint32_t inode; // 0: the entry is not used
    uint16_t rec_len;
    uint8_t name_len;
    uint8_t file_type; // 0: not known
} disk_dirent_t;

_Static_assert(sizeof(disk_superblock_t) == 208, "the superblock has the wrong layout");
_Static_assert(sizeof(disk_group_t) == 32, "the group descriptor has the wrong layout");
_Static_assert(sizeof(disk_inode_t) == 128, "the inode has the wrong layout");
_Static_assert(sizeof(disk_dirent_t) == 8, "the directory entry has the wrong layout");
