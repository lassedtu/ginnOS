#pragma once

/**
 * @file fsck.h
 * @brief fsck.ext2: the volume that is checked, and the steps of a check.
 *
 * the check only reads. it has the passes of e2fsck:
 *   1. inodes.c: each inode and its blocks; makes the maps of what is used
 *   2. dirs.c: the entries of each directory
 *   3. dirs.c: every directory has a way up to the root
 *   4. counts.c: the link counts against the names found
 *   5. counts.c: the bitmaps and the free counts against the maps
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ext2_disk.h"

// the exit status, as e2fsck
#define FSCK_OK        0
#define FSCK_LEFT      4  // the volume has problems
#define FSCK_FAILED    8  // the check could not run
#define FSCK_BAD_USAGE 16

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
    FILE *out;        // the messages go here
    int fd;
    uint32_t problems;

    disk_superblock_t super;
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
 * open a volume and read its superblock and group descriptors.
 * @param fsck gets the volume; fsck_close frees it, also after a failure.
 * @param path the device or the image.
 * @param out where the messages go.
 * @return true, or false with a message (FSCK_FAILED).
 */
bool fsck_open(fsck_t *fsck, const char *path, FILE *out);

/** free what fsck_open and the passes made. */
void fsck_close(fsck_t *fsck);

/**
 * do all the passes, and print the result.
 * @return FSCK_OK, FSCK_LEFT or FSCK_FAILED.
 */
int fsck_check(fsck_t *fsck);

/** report a problem of the volume, as printf; adds the end of the line. */
void problem(fsck_t *fsck, const char *format, ...) __attribute__((format(printf, 2, 3)));

/**
 * report that the check cannot go on.
 * @return false, for the caller to return.
 */
bool failed(fsck_t *fsck, const char *format, ...) __attribute__((format(printf, 2, 3)));

/**
 * read blocks of the volume.
 * @param block the first one; the caller checks its range.
 * @param buffer block_size bytes.
 * @return true, or false with a message.
 */
bool read_block(fsck_t *fsck, uint32_t block, void *buffer);

/** true if a block number is inside the volume and can belong to a file. */
bool block_in_range(const fsck_t *fsck, uint32_t block);

/** the first block of a group. */
uint32_t group_start(const fsck_t *fsck, uint32_t group);

/** the number of blocks in a group; the last group can be smaller. */
uint32_t group_blocks(const fsck_t *fsck, uint32_t group);

static inline bool map_get(const uint8_t *map, uint32_t bit)
{
    return (map[bit / 8u] >> (bit % 8u)) & 1u;
}

static inline void map_set(uint8_t *map, uint32_t bit)
{
    map[bit / 8u] |= (uint8_t)(1u << (bit % 8u));
}

// the passes. each returns false, with a message, if the check cannot go on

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
