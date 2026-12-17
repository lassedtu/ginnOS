#include "ktest.h"

#include "common/memory.h"
#include "common/string.h"
#include "kernel/errno.h"
#include "fs/ext2/ext2_internal.h"
#include "kernel/vfs/vfs.h"

// the test kernel boots from its own copy of the disk image, so writing to
// the root filesystem here never touches the normal build's image.
#define TEST_FILE "/ktest.tmp"
#define TEST_DIR  "/ktestdir"

// larger than one ext2 block so reads and writes cross block boundaries.
#define TEST_BYTES 5000u

// static: test bodies run on the boot stack, keep big buffers off it.
static uint8_t write_buf[TEST_BYTES];
static uint8_t read_buf[TEST_BYTES];

KTEST(ext2_create_write_read_remove)
{
    for (uint32_t i = 0; i < TEST_BYTES; i++)
        write_buf[i] = (uint8_t)(i * 7 + 3);

    vfs_remove(TEST_FILE); // leftover from an aborted earlier run, if any
    KEXPECT(kerr_ok(vfs_create(TEST_FILE)));

    vfs_file_t file;
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    KEXPECT_EQ(vfs_write(&file, TEST_BYTES, write_buf), TEST_BYTES);
    vfs_close(&file);

    vfs_stat_t st;
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE, &st)));
    KEXPECT_EQ(st.size, TEST_BYTES);

    memset(read_buf, 0, sizeof(read_buf));
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    KEXPECT_EQ(vfs_read(&file, TEST_BYTES, read_buf), TEST_BYTES);
    // reading past the end returns nothing.
    KEXPECT_EQ(vfs_read(&file, 16, read_buf), 0);
    vfs_close(&file);
    KEXPECT(memcmp(write_buf, read_buf, TEST_BYTES) == 0);

    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
    KEXPECT(kerr_failed(vfs_open(TEST_FILE, &file)));
}

KTEST(ext2_truncate)
{
    vfs_remove(TEST_FILE);
    KEXPECT(kerr_ok(vfs_create(TEST_FILE)));

    vfs_file_t file;
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    KEXPECT_EQ(vfs_write(&file, 100, write_buf), 100);
    KEXPECT(kerr_ok(vfs_truncate(&file, 0)));
    vfs_close(&file);

    vfs_stat_t st;
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE, &st)));
    KEXPECT_EQ(st.size, 0);

    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
}

KTEST(ext2_mkdir_rmdir)
{
    vfs_rmdir(TEST_DIR);
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR)));

    vfs_stat_t st;
    KEXPECT(kerr_ok(vfs_stat(TEST_DIR, &st)));
    KEXPECT_EQ(st.file_type, FS_TYPE_DIR);

    // creating the same directory twice fails.
    KEXPECT(kerr_failed(vfs_mkdir(TEST_DIR)));

    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR)));
    KEXPECT(kerr_failed(vfs_stat(TEST_DIR, &st)));
}

KTEST(ext2_missing_file)
{
    vfs_file_t file;
    vfs_stat_t st;
    KEXPECT(kerr_failed(vfs_open("/does/not/exist", &file)));
    KEXPECT(kerr_failed(vfs_stat("/does/not/exist", &st)));
    KEXPECT(kerr_failed(vfs_remove("/does/not/exist")));
}

KTEST(ext2_root_has_bin_sh)
{
    vfs_stat_t st;
    KEXPECT(kerr_ok(vfs_stat("/bin/sh", &st)));
    KEXPECT(st.size > 0);
}

/**
 * write a few bytes to a new file.
 */
static bool make_file(const char *path, const char *text)
{
    vfs_file_t file;
    vfs_remove(path);
    if (kerr_failed(vfs_create(path)) || kerr_failed(vfs_open(path, &file)))
    {
        return false;
    }
    uint32_t length = (uint32_t)strlen(text);
    bool ok = vfs_write(&file, length, text) == length;
    vfs_close(&file);
    return ok;
}

KTEST(ext2_rename_replaces_a_file)
{
    KEXPECT(make_file(TEST_FILE, "new"));
    KEXPECT(make_file(TEST_FILE "2", "old!"));
    KEXPECT(kerr_ok(vfs_rename(TEST_FILE, TEST_FILE "2")));

    vfs_stat_t st;
    KEXPECT(kerr_failed(vfs_stat(TEST_FILE, &st)));
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE "2", &st)));
    KEXPECT_EQ(st.size, 3); // the renamed file, not the replaced one
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE "2")));
}

KTEST(ext2_rename_directories)
{
    vfs_stat_t st;
    vfs_rmdir(TEST_DIR "/a/b");
    vfs_rmdir(TEST_DIR "/a");
    vfs_rmdir(TEST_DIR "/c");
    vfs_rmdir(TEST_DIR);
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR)));
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR "/a")));
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR "/a/b")));
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR "/c")));

    // not into itself, nor below itself
    KEXPECT_EQ(vfs_rename(TEST_DIR "/a", TEST_DIR "/a/b/a"), KERR_INVAL);
    // not over a directory that has entries, nor over a file
    KEXPECT_EQ(vfs_rename(TEST_DIR "/c", TEST_DIR "/a"), KERR_NOTEMPTY);
    KEXPECT(make_file(TEST_FILE, "x"));
    KEXPECT_EQ(vfs_rename(TEST_DIR "/c", TEST_FILE), KERR_NOTDIR);
    KEXPECT_EQ(vfs_rename(TEST_FILE, TEST_DIR "/c"), KERR_ISDIR);
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));

    // over an empty directory, and to another parent
    KEXPECT(kerr_ok(vfs_rename(TEST_DIR "/a/b", TEST_DIR "/c")));
    KEXPECT(kerr_failed(vfs_stat(TEST_DIR "/a/b", &st)));
    KEXPECT(kerr_ok(vfs_stat(TEST_DIR "/c", &st)));
    KEXPECT_EQ(st.file_type, FS_TYPE_DIR);

    // the moved directory's ".." follows it: it can be removed, then its
    // old and new parents
    KEXPECT(kerr_ok(vfs_rename(TEST_DIR "/c", TEST_DIR "/a/moved")));
    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR "/a/moved")));
    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR "/a")));
    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR)));
}

KTEST(ext2_rmdir_not_empty)
{
    vfs_rmdir(TEST_DIR "/in");
    vfs_rmdir(TEST_DIR);
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR)));
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR "/in")));
    KEXPECT_EQ(vfs_rmdir(TEST_DIR), KERR_NOTEMPTY);
    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR "/in")));
    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR)));
}

KTEST(ext2_file_times)
{
    vfs_stat_t st;
    KEXPECT(make_file(TEST_FILE, "t"));
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE, &st)));
    // the clock is set at boot (2020 or later); new files carry the time
    KEXPECT(st.mtime > 1577836800u);
    KEXPECT(st.ctime >= st.mtime);
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
}

KTEST(ext2_hard_link)
{
    vfs_stat_t st;
    vfs_remove(TEST_FILE "2");
    KEXPECT(make_file(TEST_FILE, "shared"));
    KEXPECT(kerr_ok(vfs_link(TEST_FILE, TEST_FILE "2")));
    KEXPECT_EQ(vfs_link(TEST_FILE, TEST_FILE "2"), KERR_EXIST);
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE "2", &st)));
    KEXPECT_EQ(st.links_count, 2);
    KEXPECT_EQ(st.size, 6);

    // the data stays until the last name goes
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE "2", &st)));
    KEXPECT_EQ(st.links_count, 1);
    KEXPECT_EQ(st.size, 6);
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE "2")));

    // a directory has one name only
    vfs_rmdir(TEST_DIR);
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR)));
    KEXPECT_EQ(vfs_link(TEST_DIR, TEST_FILE), KERR_ISDIR);
    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR)));
}

// a target longer than the 60 bytes an inode keeps: it takes a block
#define LONG_TARGET "/a/target/that/is/longer/than/the/sixty/bytes/of/i_block/in/an/inode"

KTEST(ext2_symbolic_links)
{
    char target[VFS_PATH_MAX];
    char path[VFS_PATH_MAX];
    vfs_stat_t st;

    vfs_remove(TEST_FILE "l");
    vfs_remove(TEST_FILE "L");
    KEXPECT(make_file(TEST_FILE, "data"));
    KEXPECT(kerr_ok(vfs_symlink(TEST_FILE "l", "ktest.tmp")));
    KEXPECT(kerr_ok(vfs_symlink(TEST_FILE "L", LONG_TARGET)));

    KEXPECT(kerr_ok(vfs_readlink(TEST_FILE "l", target, sizeof(target))));
    KEXPECT(strcmp(target, "ktest.tmp") == 0);
    KEXPECT(kerr_ok(vfs_readlink(TEST_FILE "L", target, sizeof(target))));
    KEXPECT(strcmp(target, LONG_TARGET) == 0);
    KEXPECT_EQ(vfs_readlink(TEST_FILE, target, sizeof(target)), KERR_INVAL);

    // a link is its own file; following it reaches the target
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE "l", &st)));
    KEXPECT_EQ(st.file_type, FS_TYPE_SYMLINK);
    strcpy(path, TEST_FILE "l");
    KEXPECT(kerr_ok(vfs_follow(path, sizeof(path), true, "/")));
    KEXPECT(strcmp(path, TEST_FILE) == 0);
    strcpy(path, TEST_FILE "l");
    KEXPECT(kerr_ok(vfs_follow(path, sizeof(path), false, "/")));
    KEXPECT(strcmp(path, TEST_FILE "l") == 0);

    // removing a link leaves the target; the long one frees its block
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE "l")));
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE "L")));
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE, &st)));
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
}

KTEST(ext2_follow_directory_links)
{
    char path[VFS_PATH_MAX];
    vfs_remove(TEST_DIR "/in/file");
    vfs_rmdir(TEST_DIR "/in");
    vfs_remove(TEST_DIR "/up");
    vfs_remove(TEST_DIR "/loop");
    vfs_rmdir(TEST_DIR);
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR)));
    KEXPECT(kerr_ok(vfs_mkdir(TEST_DIR "/in")));
    KEXPECT(make_file(TEST_DIR "/in/file", "x"));

    // a relative link to a directory, in the middle of a path
    KEXPECT(kerr_ok(vfs_symlink(TEST_DIR "/up", "in/../in")));
    strcpy(path, TEST_DIR "/up/file");
    KEXPECT(kerr_ok(vfs_follow(path, sizeof(path), false, "/")));
    KEXPECT(strcmp(path, TEST_DIR "/in/file") == 0);

    // a link to itself
    KEXPECT(kerr_ok(vfs_symlink(TEST_DIR "/loop", "loop")));
    strcpy(path, TEST_DIR "/loop");
    KEXPECT_EQ(vfs_follow(path, sizeof(path), true, "/"), KERR_LOOP);

    KEXPECT(kerr_ok(vfs_remove(TEST_DIR "/loop")));
    KEXPECT(kerr_ok(vfs_remove(TEST_DIR "/up")));
    KEXPECT(kerr_ok(vfs_remove(TEST_DIR "/in/file")));
    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR "/in")));
    KEXPECT(kerr_ok(vfs_rmdir(TEST_DIR)));
}

// past the direct blocks and the single indirect table (1 KiB blocks: 12
// direct, then 256 through one table): the cut frees part of a table
#define BIG_BYTES (300u * 1024u)

KTEST(ext2_truncate_to_a_length)
{
    vfs_file_t file;
    vfs_stat_t st;
    vfs_remove(TEST_FILE);
    KEXPECT(kerr_ok(vfs_create(TEST_FILE)));
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    for (uint32_t i = 0; i < TEST_BYTES; i++)
        write_buf[i] = (uint8_t)(i * 7 + 3);
    for (uint32_t done = 0; done < BIG_BYTES; done += TEST_BYTES)
        KEXPECT_EQ(vfs_write(&file, TEST_BYTES, write_buf), TEST_BYTES);
    vfs_close(&file);
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE, &st)));
    uint32_t big_blocks = st.blocks;

    // cut inside the single indirect range, mid block
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    KEXPECT(kerr_ok(vfs_truncate(&file, 100u * 1024u + 10u)));
    vfs_close(&file);
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE, &st)));
    KEXPECT_EQ(st.size, 100u * 1024u + 10u);
    KEXPECT(st.blocks < big_blocks);

    // grow again: the old bytes past the cut read as zeros
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    KEXPECT(kerr_ok(vfs_truncate(&file, 100u * 1024u + 4000u)));
    KEXPECT_EQ(vfs_lseek(&file, 100 * 1024 - 100, 0), 100 * 1024 - 100);
    KEXPECT_EQ(vfs_read(&file, 4100, read_buf), 4100);
    vfs_close(&file);
    uint32_t start = 100u * 1024u - 100u;
    bool kept = true;
    for (uint32_t i = 0; i < 110; i++)
        kept = kept && read_buf[i] == (uint8_t)(((start + i) % TEST_BYTES) * 7 + 3);
    KEXPECT(kept);
    bool zeros = true;
    for (uint32_t i = 110; i < 4100; i++)
        zeros = zeros && read_buf[i] == 0;
    KEXPECT(zeros);

    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
}

KTEST(ext2_file_past_4_gib)
{
    // one byte at 5 GiB: the blocks before it are a hole, so the test
    // needs only a few blocks of the disk
    const uint64_t far = 5ull << 30;
    vfs_file_t file;
    vfs_remove(TEST_FILE);
    KEXPECT(kerr_ok(vfs_create(TEST_FILE)));
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    ext2_volume_t *volume = &file.mount->ext2;
    uint32_t inode_number = file.file.ext2_file.inode;
    vfs_close(&file);

    KEXPECT(kerr_ok(ext2_write_file(volume, inode_number, far, 1, "x")));
    ext2_inode_t inode;
    KEXPECT(kerr_ok(ext2_read_inode(volume, inode_number, &inode)));
    KEXPECT(ext2_inode_size(&inode) == far + 1);
    KEXPECT(inode.i_blocks < 64); // the data block and its pointer tables
    KEXPECT(volume->superblock.s_feature_ro_compat & EXT2_FEATURE_RO_COMPAT_LARGE_FILE);

    char c[2] = {0, 0};
    KEXPECT(kerr_ok(ext2_read_file(volume, inode_number, far, 1, c)));
    KEXPECT_EQ(c[0], 'x');
    KEXPECT(kerr_ok(ext2_read_file(volume, inode_number, far - 1, 1, c)));
    KEXPECT_EQ(c[0], 0); // inside the hole

    // past what the block tables can map: refused
    uint64_t max = ext2_max_file_size(volume);
    KEXPECT_EQ(ext2_write_file(volume, inode_number, max, 1, "x"), KERR_FBIG);
    KEXPECT_EQ(ext2_truncate_file(volume, inode_number, max + 1), KERR_FBIG);

    // cut back below 4 GiB: the high half of the size is gone
    KEXPECT(kerr_ok(ext2_truncate_file(volume, inode_number, 10)));
    KEXPECT(kerr_ok(ext2_read_inode(volume, inode_number, &inode)));
    KEXPECT(ext2_inode_size(&inode) == 10);
    KEXPECT_EQ(inode.i_dir_acl, 0);

    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
}

KTEST(vfs_seek_and_size_past_4_gib)
{
    const int64_t far = 5ll << 30;
    vfs_file_t file;
    vfs_stat_t st;
    vfs_remove(TEST_FILE);
    KEXPECT(kerr_ok(vfs_create(TEST_FILE)));
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    KEXPECT(vfs_lseek(&file, far, VFS_SEEK_SET) == far);
    KEXPECT_EQ(vfs_write(&file, 1, "y"), 1);
    KEXPECT(vfs_lseek(&file, 0, VFS_SEEK_CUR) == far + 1);
    KEXPECT(vfs_lseek(&file, -1, VFS_SEEK_END) == far);
    char c = 0;
    KEXPECT_EQ(vfs_read(&file, 1, &c), 1);
    KEXPECT_EQ(c, 'y');
    vfs_close(&file);
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE, &st)));
    KEXPECT(st.size == (uint64_t)far + 1);

    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    KEXPECT(kerr_ok(vfs_truncate(&file, (uint64_t)far * 2)));
    vfs_close(&file);
    KEXPECT(kerr_ok(vfs_stat(TEST_FILE, &st)));
    KEXPECT(st.size == (uint64_t)far * 2);

    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
}

KTEST(fs_seek_position_limits)
{
    KEXPECT(fs_seek_position(10, 100, 5, 0) == 5);
    KEXPECT(fs_seek_position(10, 100, 5, 1) == 15);
    KEXPECT(fs_seek_position(10, 100, -5, 2) == 95);
    KEXPECT(fs_seek_position(10, 100, -11, 1) == -EINVAL);
    KEXPECT(fs_seek_position(10, 100, 0, 3) == -EINVAL);
    KEXPECT(fs_seek_position(1, 0, INT64_MAX, 1) == -EOVERFLOW);
    KEXPECT(fs_seek_position(0, 0, INT64_MAX, 0) == INT64_MAX);
}

static block_device_t *real_disk; // the device under the root, during the test
static uint32_t flushes;

static bool counting_flush(block_device_t *device)
{
    (void)device;
    flushes++;
    return block_device_flush(real_disk);
}

KTEST(ext2_fsync_and_sync_flush_the_disk)
{
    const char *rel;
    fs_mount_t *root = vfs_resolve_mount_path(TEST_FILE, &rel);
    KEXPECT(root != NULL);
    if (!root)
        return;

    // put a device that counts the flushes in front of the root disk
    real_disk = root->ext2.disk;
    block_device_t counter = *real_disk;
    counter.flush = counting_flush;
    root->ext2.disk = &counter;
    flushes = 0;

    vfs_remove(TEST_FILE);
    KEXPECT(kerr_ok(vfs_create(TEST_FILE)));
    vfs_file_t file;
    KEXPECT(kerr_ok(vfs_open(TEST_FILE, &file)));
    KEXPECT_EQ(vfs_write(&file, 10, write_buf), 10);
    KEXPECT(kerr_ok(vfs_fsync(&file)));
    KEXPECT_EQ(flushes, 1);
    vfs_close(&file);

    KEXPECT(kerr_ok(vfs_sync_all()));
    KEXPECT_EQ(flushes, 2); // the root is the only disk; devfs and procfs keep nothing

    root->ext2.disk = real_disk;
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
}

/** the superblock as it is on the disk under the root */
static bool disk_superblock(fs_mount_t *root, ext2_superblock_t *out)
{
    static uint8_t sectors[2 * 512];
    if (!block_device_read(root->ext2.disk, 2, 2, sectors))
        return false;
    memcpy(out, sectors, sizeof(*out));
    return true;
}

KTEST(ext2_clean_flag_follows_mount_and_unmount)
{
    const char *rel;
    fs_mount_t *root = vfs_resolve_mount_path(TEST_FILE, &rel);
    KEXPECT(root != NULL);
    if (!root)
        return;
    ext2_volume_t *volume = &root->ext2;
    ext2_superblock_t sb;

    // mounted: the disk says "in use", the volume keeps the state of the
    // mount (the test image is clean)
    KEXPECT(volume->mounted_rw);
    KEXPECT(volume->mount_state & EXT2_VALID_FS);
    KEXPECT(disk_superblock(root, &sb));
    KEXPECT((sb.s_state & EXT2_VALID_FS) == 0);
    KEXPECT(sb.s_mnt_count >= 1);
    uint16_t count = sb.s_mnt_count;

    // unmounted: clean on the disk, and the writes are refused
    KEXPECT(kerr_ok(ext2_unmount(volume)));
    KEXPECT(disk_superblock(root, &sb));
    KEXPECT(sb.s_state & EXT2_VALID_FS);
    KEXPECT_EQ(vfs_create(TEST_FILE), KERR_ROFS);
    KEXPECT(fs_is_read_only(root));

    // a check writes the superblock of the read-only volume
    uint16_t memory_count = volume->superblock.s_mnt_count;
    volume->superblock.s_mnt_count = (uint16_t)(count + 10);
    KEXPECT(write_superblock(volume));
    volume->superblock.s_mnt_count = memory_count;

    // mounted again: in use, one more mount than on the disk, and writes work
    KEXPECT_EQ(vfs_remount_rw("/no-mount"), KERR_INVAL);
    KEXPECT(kerr_ok(vfs_remount_rw("/")));
    KEXPECT(!fs_is_read_only(root));
    KEXPECT(disk_superblock(root, &sb));
    KEXPECT((sb.s_state & EXT2_VALID_FS) == 0);
    KEXPECT_EQ(sb.s_mnt_count, count + 11);

    // a second remount changes nothing
    KEXPECT(kerr_ok(vfs_remount_rw("/")));
    KEXPECT_EQ(volume->superblock.s_mnt_count, count + 11);
    KEXPECT(kerr_ok(vfs_create(TEST_FILE)));
    KEXPECT(kerr_ok(vfs_remove(TEST_FILE)));
}

KTEST(ext2_error_marks_the_disk_and_keeps_the_counts)
{
    const char *rel;
    fs_mount_t *root = vfs_resolve_mount_path(TEST_FILE, &rel);
    KEXPECT(root != NULL);
    if (!root)
        return;
    ext2_volume_t *volume = &root->ext2;
    uint16_t mount_state = volume->mount_state;
    uint16_t state = volume->superblock.s_state;

    uint32_t block;
    KEXPECT(alloc_block(volume, &block));
    KEXPECT(free_block(volume, block));
    uint32_t free_blocks = volume->superblock.s_free_blocks_count;

    // a second free is damaged data: reported, and the count stays
    KEXPECT(free_block(volume, block));
    KEXPECT_EQ(volume->superblock.s_free_blocks_count, free_blocks);
    KEXPECT(volume->mount_state & EXT2_ERROR_FS);
    ext2_superblock_t sb;
    KEXPECT(disk_superblock(root, &sb));
    KEXPECT(sb.s_state & EXT2_ERROR_FS);

    // a block number past the end is refused
    KEXPECT(!free_block(volume, volume->block_count));

    // s_errors decides if the writes go on after an error
    KEXPECT(!fs_is_read_only(root));
    uint16_t errors = volume->superblock.s_errors;
    volume->superblock.s_errors = EXT2_ERRORS_RO;
    KEXPECT(!free_block(volume, volume->block_count));
    KEXPECT(fs_is_read_only(root));
    KEXPECT_EQ(vfs_create(TEST_FILE), KERR_ROFS);
    volume->superblock.s_errors = errors;
    volume->read_only = false;

    // the test made the error: take it away again
    volume->mount_state = mount_state;
    volume->superblock.s_state = state;
    KEXPECT(write_superblock(volume));
}
