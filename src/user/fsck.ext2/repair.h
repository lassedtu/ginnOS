#pragma once

/**
 * @file repair.h
 * @brief fsck.ext2: the changes of a volume that the repairs are made of.
 *
 * the new blocks and inodes come from the maps of pass 1, which must be
 * complete. pass 5 writes the bitmaps. each function returns false, with a
 * message, if a read or a write fails or the volume is full.
 */

#include "fsck.h"

/** read an inode. @param number 1 to the number of inodes. */
bool read_inode(fsck_t *fsck, uint32_t number, disk_inode_t *inode);

/** write an inode; the bytes after the first 128 do not change. */
bool write_inode(fsck_t *fsck, uint32_t number, const disk_inode_t *inode);

/** empty an inode, so that it is free. */
void clear_inode(disk_inode_t *inode);

/** take a free block. @param block gets its number; its data is not changed. */
bool take_block(fsck_t *fsck, uint32_t *block);

/** add a block to the list for pass 2. */
bool add_dir_block(fsck_t *fsck, uint32_t dir, uint32_t index, uint32_t block);

/**
 * give a directory all its blocks from the first up to an end: new blocks,
 * with no entries, where it has holes.
 * @param end the number of blocks that it gets.
 */
bool fill_dir(fsck_t *fsck, uint32_t dir, uint32_t end);

/**
 * make "." and ".." at the start of the first block of a directory.
 * @param data the block, in memory.
 * @param length the bytes for the two entries; 24 or more.
 */
void make_dots(const fsck_t *fsck, uint8_t *data, uint32_t length, uint32_t dir, uint32_t parent);

/** change where the ".." of a directory points. */
bool set_parent(fsck_t *fsck, uint32_t dir, uint32_t parent);

/** remove the name of a directory from the directory that has it. */
bool remove_child(fsck_t *fsck, uint32_t dir, uint32_t child);

/** the type in a directory entry for a mode (MODE_*); 0 if the volume has none. */
uint8_t entry_type(const fsck_t *fsck, uint16_t mode);

/**
 * give an inode without a name the name "#NUMBER" in /lost+found. makes
 * that directory if it does not exist.
 */
bool rescue_inode(fsck_t *fsck, uint32_t number);
