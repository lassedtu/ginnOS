#pragma once

/**
 * @file fsck.h
 * @brief fsck.ext2: the volume that is checked, and the steps of a check.
 *
 * the check has the passes of e2fsck:
 *   1. inodes.c: each inode and its blocks; makes the maps of what is used
 *   2. dirs.c: the entries of each directory
 *   3. dirs.c: every directory has a way up to the root
 *   4. counts.c: the link counts against the names found
 *   5. counts.c: the bitmaps and the free counts against the maps
 *
 * a pass asks fix() or fix_safe() for each problem, and repairs it when
 * the answer is true. after a pass that repaired something, check.c starts
 * again from pass 1, so a pass always sees maps that agree with the disk.
 * the repair is complete when all passes find no problem.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ext2_disk.h"

// the exit status, as e2fsck
#define FSCK_OK        0
#define FSCK_REPAIRED  1  // the volume had problems, and has none now
#define FSCK_LEFT      4  // the volume has problems
#define FSCK_FAILED    8  // the check could not run
#define FSCK_BAD_USAGE 16

typedef enum
{
    FSCK_CHECK,  // change nothing (-n)
    FSCK_PREEN,  // repair what loses no data, and stop at the rest (-p)
    FSCK_REPAIR, // repair all (-y)
} fsck_mode_t;

// a block of a directory, for pass 2
typedef struct
{
    uint32_t dir;   // the inode of the directory
    uint32_t index; // 0 for the first block of the directory
    uint32_t block;
} dir_block_t;

typedef struct
{
    const char *name; // the device or the image, for the messages
    FILE *out;        // the messages go here; NULL for none
    int fd;
    fsck_mode_t mode;
    bool stop;         // FSCK_PREEN found a problem that it may not repair
    uint32_t problems; // of this round
    uint32_t repairs;  // of this round

    disk_superblock_t super;
    uint8_t super_block[SUPERBLOCK_SIZE]; // as on the disk, with the fields not in super
    bool from_backup;  // super and groups are the copies in group 1
    uint32_t block_size;
    uint32_t inode_size;
    uint32_t first_inode; // the first that is not reserved
    uint32_t group_count;
    disk_group_t *groups;

    // what pass 1 finds. the maps have one bit for each block or inode
    uint8_t *used_blocks; // bit n is block n
    uint8_t *attr_blocks; // extended attributes: files can share such a block
    uint8_t *used_inodes; // bit n is inode n
    uint16_t *modes;      // the file type of each used inode (MODE_*), 0 if it is not valid
    uint16_t *links;      // i_links_count of each used inode
    dir_block_t *dir_blocks;
    uint32_t dir_block_count;
    uint32_t dir_block_max;

    // what pass 2 finds, for each inode
    uint32_t *names;   // the entries that point to it, with "." and ".."
    uint32_t *parents; // of a directory: the directory that has its name
    uint32_t *dotdots; // of a directory: where its ".." points
} fsck_t;

/**
 * open a volume and read its superblock and group descriptors. when they
 * are damaged, the copies in group 1 are used.
 * @param fsck gets the volume; fsck_close frees it, also after a failure.
 * @param path the device or the image.
 * @param mode what the check may change.
 * @param out where the messages go.
 * @return true, or false with a message (FSCK_FAILED).
 */
bool fsck_open(fsck_t *fsck, const char *path, fsck_mode_t mode, FILE *out);

/** free what fsck_open and the passes made. */
void fsck_close(fsck_t *fsck);

/**
 * do all the passes, repair as the mode says, and print the result.
 * @return FSCK_OK, FSCK_REPAIRED, FSCK_LEFT or FSCK_FAILED.
 */
int fsck_check(fsck_t *fsck);

/**
 * report a problem, as printf; adds the end of the line.
 * @return true if the caller must repair it: only with FSCK_REPAIR.
 */
bool fix(fsck_t *fsck, const char *format, ...) __attribute__((format(printf, 2, 3)));

/**
 * as fix, for a problem whose repair loses no data. it is also true with
 * FSCK_PREEN.
 */
bool fix_safe(fsck_t *fsck, const char *format, ...) __attribute__((format(printf, 2, 3)));

/** report a problem that fsck.ext2 cannot repair. */
void problem(fsck_t *fsck, const char *format, ...) __attribute__((format(printf, 2, 3)));

/**
 * report that the check cannot go on.
 * @return false, for the caller to return.
 */
bool failed(fsck_t *fsck, const char *format, ...) __attribute__((format(printf, 2, 3)));

/**
 * read a block of the volume.
 * @param block its number; the caller checks the range.
 * @param buffer block_size bytes.
 * @return true, or false with a message.
 */
bool read_block(fsck_t *fsck, uint32_t block, void *buffer);

/** write a block of the volume; the parameters are as for read_block. */
bool write_block(fsck_t *fsck, uint32_t block, const void *buffer);

/** write the superblock. @return true, or false with a message. */
bool write_super(fsck_t *fsck);

/** write the group descriptors. @return true, or false with a message. */
bool write_groups(fsck_t *fsck);

/** put all writes on the media. @return true, or false with a message. */
bool flush_volume(fsck_t *fsck);

/** true if a block number is inside the volume and can belong to a file. */
bool block_in_range(const fsck_t *fsck, uint32_t block);

/** the first block of a group. */
uint32_t group_start(const fsck_t *fsck, uint32_t group);

/** the number of blocks in a group; the last group can be smaller. */
uint32_t group_blocks(const fsck_t *fsck, uint32_t group);

/** true if a group has a copy of the superblock and the descriptors. */
bool group_has_super(const fsck_t *fsck, uint32_t group);

/** the blocks after a superblock for the descriptors and their reserve. */
uint32_t descriptor_blocks(const fsck_t *fsck);

/** the blocks of the inode table of a group. */
uint32_t table_blocks(const fsck_t *fsck);

static inline bool map_get(const uint8_t *map, uint32_t bit)
{
    return (map[bit / 8u] >> (bit % 8u)) & 1u;
}

static inline void map_set(uint8_t *map, uint32_t bit)
{
    map[bit / 8u] |= (uint8_t)(1u << (bit % 8u));
}

// the passes. each returns false, with a message, if the check cannot go on

/** pass 0: write back a superblock that came from a backup. */
bool check_super_copy(fsck_t *fsck);

/** pass 1: check each inode and its blocks, and make the maps. */
bool check_inodes(fsck_t *fsck);

/** pass 2: check the entries of each directory. */
bool check_dirs(fsck_t *fsck);

/** pass 3: check that each directory can be reached from the root. */
bool check_connections(fsck_t *fsck);

/** pass 4: check the link count of each inode. */
bool check_links(fsck_t *fsck);

/** pass 5: check the bitmaps and the free counts. */
bool check_counts(fsck_t *fsck);
