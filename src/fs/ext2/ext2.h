#pragma once

#include "common/stdint.h"
#include "common/error.h"
#include "drivers/disk/block_device.h"

#define EXT2_SUPERBLOCK_OFFSET 1024u  // byte offset of superblock from start of partition
#define EXT2_SUPERBLOCK_MAGIC 0xEF53u // magic number in superblock to identify ext2 filesystem
#define EXT2_NDIR_BLOCKS 12u          // number of direct block pointers in an inode

#define EXT2_INODE_ROOT 2u // inode number of the root directory

#define EXT2_FT_REG_FILE 1u // file type value for regular files in directory entries
#define EXT2_FT_DIR 2u      // file type value for directories in directory entries
#define EXT2_FT_CHRDEV 3u   // file type value for character devices in directory entries
#define EXT2_FT_BLKDEV 4u   // file type value for block devices in directory entries
#define EXT2_FT_FIFO 5u     // file type value for named pipes in directory entries
#define EXT2_FT_SYMLINK 7u  // file type value for symbolic links in directory entries

#define EXT2_S_IFREG 0x8000u // file type value for regular files in inode mode field
#define EXT2_S_IFDIR 0x4000u // file type value for directories in inode mode field
#define EXT2_S_IFLNK 0xA000u // file type value for symbolic links in inode mode field
#define EXT2_S_IFIFO 0x1000u // file type value for named pipes in inode mode field
#define EXT2_S_IFCHR 0x2000u // file type value for character devices in inode mode field
#define EXT2_S_IFBLK 0x6000u // file type value for block devices in inode mode field
#define EXT2_LINK_MAX 32000u // the most names (hard links) an inode may have
#define EXT2_S_IFMT 0xF000u  // bitmask for extracting file type from inode mode field

#define EXT2_FEATURE_INCOMPAT_COMPRESSION 0x0001u // incompatible feature set flag for compression support
#define EXT2_FEATURE_INCOMPAT_FILETYPE 0x0002u    // incompatible feature set flag for file type support
#define EXT2_FEATURE_INCOMPAT_RECOVER 0x0004u     // incompatible feature set flag for journal recovery support
#define EXT2_FEATURE_INCOMPAT_JOURNAL_DEV 0x0008u // incompatible feature set flag for journal device support
#define EXT2_FEATURE_INCOMPAT_META_BG 0x0010u     // incompatible feature set flag for meta block group support
#define EXT2_FEATURE_INCOMPAT_EXTENTS 0x0040u     // incompatible feature set flag for extent support
#define EXT2_FEATURE_INCOMPAT_64BIT 0x0080u       // incompatible feature set flag for 64-bit support
#define EXT2_FEATURE_INCOMPAT_MMP 0x0100u         // incompatible feature set flag for multiple mount protection support
#define EXT2_FEATURE_INCOMPAT_FLEX_BG 0x0200u     // incompatible feature set flag for flexible block group support

// s_state: the bits of the file system state
#define EXT2_VALID_FS 0x0001u // unmounted cleanly (or checked); clear while mounted
#define EXT2_ERROR_FS 0x0002u // the driver found damaged data

// s_errors: what the driver does when it finds damaged data
#define EXT2_ERRORS_CONTINUE 1u // continue as if nothing happened
#define EXT2_ERRORS_RO       2u // remount read-only
#define EXT2_ERRORS_PANIC    3u // stop the kernel

// the s_max_mnt_count that a mount sets when it is 0, as Linux
#define EXT2_DFL_MAX_MNT_COUNT 20u

#define EXT2_FEATURE_RO_COMPAT_LARGE_FILE 0x0002u // a file has a size of 2 GiB or more

#define EXT2_MAX_BLOCK_SIZE 4096u // maximum block size supported by ext2 filesystem (in bytes)
#define EXT2_MAX_INODE_SIZE 256u  // maximum inode size supported by ext2 filesystem (in bytes)
#define EXT2_NAME_MAX 256u        // maximum file/directory name length (255 chars + null terminator)

typedef struct __attribute__((packed))
{
    uint32_t s_inodes_count;      // total number of inodes in file system
    uint32_t s_blocks_count;      // total number of blocks in file system
    uint32_t s_r_blocks_count;    // number of reserved blocks for superuser
    uint32_t s_free_blocks_count; // total number of unallocated blocks
    uint32_t s_free_inodes_count; // total number of unallocated inodes
    uint32_t s_first_data_block;  // block number of the block containing the superblock (also the starting block number, NOT always zero.)
    uint32_t s_log_block_size;    // log_2 (block size) - 10. (In other words, the number to shift 1,024 to the left by to obtain the block size)
    uint32_t s_log_frag_size;     // log_2 (fragment size) - 10. (In other words, the number to shift 1,024 to the left by to obtain the fragment size)
    uint32_t s_blocks_per_group;  // number of blocks in each block group
    uint32_t s_frags_per_group;   // number of fragments in each block group
    uint32_t s_inodes_per_group;  // number of inodes in each block group
    uint32_t s_mtime;             // time of last mount (POSIX time)
    uint32_t s_wtime;             // time of last write (POSIX time)
    uint16_t s_mnt_count;         // number of times volume has been mounted since last consistency check (fsck)
    uint16_t s_max_mnt_count;     // maximum number of times volume can be mounted before a consistency check (fsck) is forced
    uint16_t s_magic;             // ext2 signature (0xef53), used to help confirm the presence of ext2 on a volume
    uint16_t s_state;             // file system state
    uint16_t s_errors;            // behavior when detecting errors
    uint16_t s_minor_rev_level;   // minor portion of version (combine with major portion to construct full version field)
    uint32_t s_lastcheck;         // POSIX time of last consistency check (fsck)
    uint32_t s_checkinterval;     // interval (in POSIX time) between forced consistency checks (fsck)
    uint32_t s_creator_os;        // operating system ID from which the filesystem on this volume was created
    uint32_t s_rev_level;         // major portion of version (combine with minor portion to construct full version field)
    uint16_t s_def_resuid;        // user ID that can use reserved blocks
    uint16_t s_def_resgid;        // group ID that can use reserved blocks
    uint32_t s_first_ino;         // first non-reserved inode (usually 11, but can be larger if the superblock is backed up)
    uint16_t s_inode_size;        // size of each inode structure
    uint16_t s_block_group_nr;    // block group number of this superblock
    uint32_t s_feature_compat;    // compatible feature set flags
    uint32_t s_feature_incompat;  // incompatible feature set flags
    uint32_t s_feature_ro_compat; // read-only compatible feature set flags
} ext2_superblock_t;

typedef struct __attribute__((packed))
{
    uint32_t bg_block_bitmap;      // block number of the block bitmap for this block group
    uint32_t bg_inode_bitmap;      // block number of the inode bitmap for this block group
    uint32_t bg_inode_table;       // block number of the starting block of the inode table for this block group
    uint16_t bg_free_blocks_count; // number of unallocated blocks in this block group
    uint16_t bg_free_inodes_count; // number of unallocated inodes in this block group
    uint16_t bg_used_dirs_count;   // number of allocated inodes that are directories in this block group
    uint16_t bg_pad;               // padding to align to 4-byte boundary
    uint8_t bg_reserved[12];       // reserved for future use
} ext2_block_group_desc_t;

typedef struct __attribute__((packed))
{
    uint16_t i_mode;        // file type and access permissions
    uint16_t i_uid;         // user ID of the owner
    uint32_t i_size;        // size of the file in bytes
    uint32_t i_atime;       // time of last access (POSIX time)
    uint32_t i_ctime;       // time of last status change (POSIX time)
    uint32_t i_mtime;       // time of last modification (POSIX time)
    uint32_t i_dtime;       // time of deletion (POSIX time)
    uint16_t i_gid;         // group ID of the owner
    uint16_t i_links_count; // number of hard links to the file
    uint32_t i_blocks;      // number of 512-byte blocks allocated to the file
    uint32_t i_flags;       // file flags
    uint32_t i_osd1;        // OS-dependent value
    uint32_t i_block[15];   // pointers to the blocks containing the file's data (12 direct, 1 single indirect, 1 double indirect, 1 triple indirect)
    uint32_t i_generation;  // file version (used by NFS)
    uint32_t i_file_acl;    // pointer to extended attribute block
    uint32_t i_dir_acl;     // pointer to extended attribute block (for directories) or high 32 bits of file size (for regular files)
    uint32_t i_faddr;       // pointer to the fragment address (used for filesystems with fragments)
    uint8_t i_osd2[12];     // OS-dependent value
} ext2_inode_t;

typedef struct __attribute__((packed))
{
    uint32_t inode;    // inode number of the file or directory entry
    uint16_t rec_len;  // length of this directory entry record in bytes
    uint8_t name_len;  // length of the name field in bytes
    uint8_t file_type; // type of the file or directory (e.g., regular file, directory, symbolic link)
} ext2_dir_entry_t;

typedef struct
{
    block_device_t *disk;                // pointer to the block device used by this filesystem
    ext2_superblock_t superblock;        // cached superblock for mutation helpers
    uint16_t mount_state; // s_state at ext2_mount_rw, and EXT2_ERROR_FS after an error: an unmount writes it back
    bool mounted_rw;      // ext2_mount_rw ran: the superblock has the state of a mounted volume
    bool read_only;       // writes are refused: before ext2_mount_rw, after ext2_unmount, after some errors
    uint32_t block_size;               // size of each block in bytes (calculated as 1024 << s_log_block_size)
    uint32_t block_shift;              // log2 of block_size: a byte offset >> block_shift is its block index
    uint32_t sectors_per_block;        // number of sectors in each block (calculated as block_size / EXT2_SECTOR_SIZE)
    uint32_t inode_size;               // size of each inode structure in bytes (from s_inode_size, defaulting to 128 if zero)
    uint32_t first_data_block;         // block number of the first data block in the filesystem (from s_first_data_block)
    uint32_t block_count;              // total number of blocks in the filesystem
    uint32_t inode_count;              // total number of inodes in the filesystem
    uint32_t first_non_reserved_inode; // first non-reserved inode number
    uint32_t block_group_count;        // total number of block groups in the filesystem (calculated from s_blocks_count and s_blocks_per_group)
    uint32_t blocks_per_group;         // number of blocks in each block group (from s_blocks_per_group)
    uint32_t inodes_per_group;         // number of inodes in each block group (from s_inodes_per_group)
    uint32_t bgdt_start_block;         // block number of the starting block of the block group descriptor table (calculated as first_data_block + 1)

    // heap-allocated scratch buffers (allocated during ext2_initialize)
    uint8_t *buf_sector;               // sector-sized I/O buffer (EXT2_SECTOR_SIZE bytes)
    uint8_t *buf_block;                // general block buffer (block_size bytes)
    uint8_t *buf_block2;               // scratch for single-indirect resolution
    uint8_t *buf_block3;               // scratch for double-indirect resolution
    uint8_t *buf_block4;               // scratch for triple-indirect resolution
    uint8_t *buf_inode;                // inode read buffer (inode_size bytes)
    uint8_t *buf_bitmap;               // bitmap I/O buffer (block_size bytes)
} ext2_volume_t;

typedef struct
{
    uint32_t inode;         // inode number of the file or directory
    uint64_t size;          // size of the file in bytes
    uint64_t cursor;        // current position in the file for reading or writing
    uint8_t file_type;      // type of the file (e.g., regular file, directory)
    uint8_t is_open;        // flag indicating whether the file is open
    ext2_volume_t *volume;    // pointer to the ext2_volume_t structure representing the filesystem volume
    ext2_inode_t inode_cache; // cached inode structure for the file, used to avoid repeated inode reads
} ext2_file_t;

typedef struct
{
    uint32_t inode;    // inode number of the file or directory entry
    uint8_t file_type; // type of the file or directory (e.g., regular file, directory)
    uint32_t size;     // size of the file in bytes (for regular files) or number of entries (for directories)
    char name[EXT2_NAME_MAX]; // null-terminated name of the file or directory entry (maximum length of 255 characters plus null terminator)
} ext2_directory_entry_t;

/**
 * where the driver gets the time for inode times, in seconds since 1970.
 * the kernel sets it at boot; while it is NULL (the bootloader) the driver
 * uses a fixed time.
 */
extern uint32_t (*ext2_clock)(void);

/**
 * the time for inode times: ext2_clock, or a fixed time without one.
 */
uint32_t ext2_now(void);

/**
 * write an inode back to the volume.
 * @return true on success.
 */
bool ext2_write_inode(ext2_volume_t *volume, uint32_t inode_number, const ext2_inode_t *inode);

/**
 * initialize an ext2 volume from a disk.
 * @param volume volume object to initialize.
 * @param disk initialized block device backend.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t ext2_initialize(ext2_volume_t *volume, block_device_t *disk);

/**
 * where the driver reports the state of a volume at mount and damaged data.
 * the kernel sets it at boot; while it is NULL (the bootloader) the driver
 * reports nothing.
 * @param message the report.
 * @param detail what is damaged, or NULL.
 */
extern void (*ext2_report)(const char *message, const char *detail);

/**
 * start to use a volume for writes, as Linux's ext2_setup_super. the
 * volume is read-only after ext2_initialize and after ext2_unmount.
 *
 * reads the superblock again, because fsck.ext2 can have written it, and
 * reports a volume that was not unmounted cleanly, has errors, or reached
 * its maximum mount count. then clears EXT2_VALID_FS, adds one to
 * s_mnt_count, sets s_mtime and writes the superblock. a power cut from now
 * until ext2_unmount leaves the volume without EXT2_VALID_FS.
 * @return KERR_OK (also if the writes were allowed already), KERR_IO, or
 *         KERR_INVAL if the superblock is now of another volume. after an
 *         error the volume stays read-only.
 */
kerr_t ext2_mount_rw(ext2_volume_t *volume);

/**
 * stop the writes to a volume, as Linux's ext2_put_super: write back the
 * state of the mount (EXT2_VALID_FS only if the volume had it at the mount
 * and no error came after), and refuse the writes from now on. the caller
 * flushes the device.
 * @return KERR_OK (also for a volume that ext2_mount_rw did not start), or
 *         KERR_IO.
 */
kerr_t ext2_unmount(ext2_volume_t *volume);

/**
 * record that the driver found damaged data: report it, and set
 * EXT2_ERROR_FS on the disk, so the next mount and fsck see it. if
 * s_errors is EXT2_ERRORS_RO, the volume becomes read-only. the same for
 * EXT2_ERRORS_PANIC: a panic would only lose more.
 * @param volume the volume.
 * @param what what is damaged, for the report.
 */
void ext2_error(ext2_volume_t *volume, const char *what);

/**
 * read one inode by inode number.
 * @param volume initialized ext2 volume.
 * @param inode_number inode to read.
 * @param inode_out output inode.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t ext2_read_inode(ext2_volume_t *volume, uint32_t inode_number, ext2_inode_t *inode_out);

/**
 * list entries in a directory inode.
 * @param volume initialized ext2 volume.
 * @param inode_number directory inode number.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t ext2_list_directory(ext2_volume_t *volume, uint32_t inode_number);

/**
 * the size of an inode's file in bytes. a regular file keeps the high 32
 * bits in i_dir_acl.
 * @param inode the inode.
 * @return the size.
 */
uint64_t ext2_inode_size(const ext2_inode_t *inode);

/**
 * the largest size a regular file can have on a volume: what the direct,
 * single, double and triple indirect blocks can map, and at most what
 * i_blocks can count (2 TiB). on a revision 0 volume (no feature flags),
 * 2 GiB - 1.
 * @param volume the volume.
 * @return the size in bytes.
 */
uint64_t ext2_max_file_size(const ext2_volume_t *volume);

/**
 * read bytes from a file inode into buffer.
 * @param volume initialized ext2 volume.
 * @param inode_number file inode number.
 * @param offset byte offset in file.
 * @param length bytes to read.
 * @param buffer destination buffer.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t ext2_read_file(ext2_volume_t *volume, uint32_t inode_number, uint64_t offset, uint32_t length, void *buffer);

/**
 * create a regular file at an absolute path.
 */
kerr_t ext2_create_file(ext2_volume_t *volume, const char *path);

/**
 * create a directory at an absolute path.
 */
kerr_t ext2_create_dir(ext2_volume_t *volume, const char *path);

/**
 * remove a regular file at an absolute path.
 */
kerr_t ext2_remove_file(ext2_volume_t *volume, const char *path);

/**
 * remove a directory at an absolute path.
 */
kerr_t ext2_remove_dir(ext2_volume_t *volume, const char *path);

/**
 * rename a file or directory (both paths absolute and normalized).
 * an existing new_path is replaced first, as POSIX rename does: a file by
 * a file, an empty directory by a directory. this is not atomic: if the
 * rename then fails, the replaced entry is gone.
 * @return KERR_OK, KERR_INVAL (a directory into itself), KERR_ISDIR,
 *         KERR_NOTDIR, KERR_NOTEMPTY, KERR_NOTFOUND, KERR_NOSPC or KERR_IO.
 */
kerr_t ext2_rename(ext2_volume_t *volume, const char *old_path, const char *new_path);

/**
 * resolve an absolute path to an inode.
 * @param volume initialized ext2 volume.
 * @param path absolute path.
 * @param inode_out resolved inode.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t ext2_lookup_path(ext2_volume_t *volume, const char *path, uint32_t *inode_out);

/**
 * find the first symbolic link along a path.
 * @param follow_last also the last name of the path, when it is a link.
 * @param target gets the link's target, with a NUL.
 * @param end_out gets the length of the path up to and with the link's
 *        name, or 0 when there is no link (or a name is missing).
 * @return KERR_OK, KERR_RANGE (the target is longer than size), KERR_IO.
 */
kerr_t ext2_find_link(ext2_volume_t *volume, const char *path, bool follow_last, char *target,
                      uint32_t size, uint32_t *end_out);

/**
 * read a symbolic link's target, with a NUL.
 * @return KERR_OK, KERR_INVAL (not a link), KERR_RANGE (too long for size),
 *         KERR_NOTFOUND.
 */
kerr_t ext2_readlink(ext2_volume_t *volume, const char *path, char *target, uint32_t size);

/**
 * make a symbolic link at path that points at target.
 * @return KERR_OK, KERR_EXIST, KERR_RANGE (the target is not shorter than
 *         a block), KERR_NOTFOUND (no parent), KERR_NOSPC.
 */
kerr_t ext2_symlink(ext2_volume_t *volume, const char *path, const char *target);

/**
 * give the file at old_path one more name, new_path.
 * @return KERR_OK, KERR_ISDIR (a directory), KERR_EXIST, KERR_RANGE (too
 *         many links), KERR_NOTFOUND, KERR_NOSPC.
 */
kerr_t ext2_link(ext2_volume_t *volume, const char *old_path, const char *new_path);

/**
 * make a named pipe or a device node.
 * @param mode the type (EXT2_S_IFIFO, EXT2_S_IFCHR, EXT2_S_IFBLK) and the
 *        permission bits.
 * @param major the device's numbers (a device node only).
 * @return KERR_OK, KERR_EXIST, KERR_NOTFOUND (no parent), KERR_NOSPC,
 *         KERR_INVAL (another type).
 */
kerr_t ext2_mknod(ext2_volume_t *volume, const char *path, uint32_t mode, uint32_t major,
                  uint32_t minor);

/**
 * the numbers of a device node, as ext2_mknod stored them.
 */
void ext2_device_numbers(const ext2_inode_t *inode, uint32_t *major, uint32_t *minor);

/**
 * open a file or directory by absolute path.
 * @param volume initialized ext2 volume.
 * @param path absolute path.
 * @param file output file handle.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t ext2_open(ext2_volume_t *volume, const char *path, ext2_file_t *file);

/**
 * read bytes from an open ext2 file handle.
 * @param file open file handle.
 * @param byteCount max bytes to read.
 * @param dataOut destination buffer.
 * @return number of bytes read.
 */
uint32_t ext2_read(ext2_file_t *file, uint32_t byteCount, void *dataOut);

/**
 * write bytes to an open ext2 file at the current cursor position.
 * allocates blocks as needed. advances the cursor.
 * @param file open file handle.
 * @param byteCount bytes to write.
 * @param dataIn source buffer.
 * @return number of bytes actually written, or 0 on failure.
 */
uint32_t ext2_write(ext2_file_t *file, uint32_t byteCount, const void *dataIn);

/**
 * cut or grow an open file to length bytes (growth reads as zeros). the
 * cursor stays.
 * @return KERR_OK, or KERR_IO.
 */
kerr_t ext2_truncate(ext2_file_t *file, uint64_t length);

/**
 * read one directory entry from an open directory handle.
 * @param file open directory handle.
 * @param entryOut output directory entry.
 * @return KERR_OK when an entry is read. KERR_NOENT when done or on failure.
 */
kerr_t ext2_read_entry(ext2_file_t *file, ext2_directory_entry_t *entryOut);

/**
 * close an open ext2 file handle.
 * @param file file handle to close.
 */
void ext2_close(ext2_file_t *file);

/**
 * write bytes to a file inode.
 * allocates blocks as needed (direct blocks only, up to 48KB with 4K blocks).
 * @param volume initialized ext2 volume.
 * @param inode_number file inode number.
 * @param offset byte offset in file to start writing.
 * @param length bytes to write.
 * @param buffer source data.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t ext2_write_file(ext2_volume_t *volume, uint32_t inode_number, uint64_t offset, uint32_t length, const void *buffer);

/**
 * cut or grow a file to length bytes. the blocks past a shorter end are
 * freed; a longer file gets a hole, which reads as zeros.
 * @param volume initialized ext2 volume.
 * @param inode_number file inode number.
 * @param length the new size.
 * @return KERR_OK on success, or an error code on failure.
 */
kerr_t ext2_truncate_file(ext2_volume_t *volume, uint32_t inode_number, uint64_t length);
