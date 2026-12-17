/**
 * the tests of fsck.ext2: a small volume that is made by hand, damaged in
 * one place for each case. each case names the message that must come, and
 * says if -p repairs it. after -y the volume must have no problems.
 */

#include "../fsck.h"
#include "hosttest.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define IMAGE "volume.ext2"

// the volume: one group, blocks of 1 KiB, inodes of 128 bytes
enum
{
    BLOCK = 1024,
    BLOCKS = 64,
    INODES = 16,

    AT_SUPER = 1,
    AT_GROUPS,
    AT_BLOCK_BITMAP,
    AT_INODE_BITMAP,
    AT_TABLE,    // two blocks
    AT_ROOT = 7, // the data of the directories
    AT_DIR,
    AT_FILE,                // 12 blocks
    AT_INDIRECT = AT_FILE + 12,
    AT_LAST,     // the 13th block of the file
    AT_FREE,     // the first free block

    INO_DIR = 11,
    INO_FILE,
    INO_LINK,
    INO_FREE, // the first free inode
};

static _Alignas(8) uint8_t image[BLOCKS * BLOCK];

static void *block_at(uint32_t block)
{
    return image + block * BLOCK;
}

static disk_superblock_t *super(void)
{
    return block_at(AT_SUPER);
}

static disk_group_t *group(void)
{
    return block_at(AT_GROUPS);
}

static disk_inode_t *inode_at(uint32_t number)
{
    return (disk_inode_t *)block_at(AT_TABLE) + (number - 1);
}

/** add an entry to a directory block, and give the offset after it. */
static uint32_t add_entry(uint32_t block, uint32_t offset, uint32_t inode, const char *name,
                          uint8_t type, bool last)
{
    disk_dirent_t *entry = (disk_dirent_t *)((uint8_t *)block_at(block) + offset);
    uint32_t length = (uint32_t)strlen(name);
    entry->inode = inode;
    entry->name_len = (uint8_t)length;
    entry->file_type = type;
    entry->rec_len = (uint16_t)(last ? BLOCK - offset : (sizeof(*entry) + length + 3u) & ~3u);
    memcpy(entry + 1, name, length);
    return offset + entry->rec_len;
}

/** find an entry by its name. */
static disk_dirent_t *entry_at(uint32_t block, const char *name)
{
    for (uint32_t offset = 0; offset < BLOCK;)
    {
        disk_dirent_t *entry = (disk_dirent_t *)((uint8_t *)block_at(block) + offset);
        if (entry->name_len == strlen(name) && memcmp(entry + 1, name, entry->name_len) == 0)
        {
            return entry;
        }
        offset += entry->rec_len;
    }
    abort();
}

static void set_bit(uint32_t bitmap, uint32_t bit, bool value)
{
    uint8_t *byte = (uint8_t *)block_at(bitmap) + bit / 8u;
    uint8_t mask = (uint8_t)(1u << (bit % 8u));
    *byte = value ? *byte | mask : *byte & (uint8_t)~mask;
}

/**
 * make a volume without problems:
 *   /dir        a directory
 *   /dir/hard   a second name of /file
 *   /file       13 blocks, so it has an indirect block
 *   /link       a symbolic link with the target in the inode
 */
static void make_volume(void)
{
    memset(image, 0, sizeof(image));
    *super() = (disk_superblock_t){
        .inodes_count = INODES,
        .blocks_count = BLOCKS,
        .free_blocks_count = BLOCKS - AT_FREE,
        .free_inodes_count = INODES - INO_FREE + 1,
        .first_data_block = 1,
        .blocks_per_group = 8192,
        .frags_per_group = 8192,
        .inodes_per_group = INODES,
        .magic = SUPERBLOCK_MAGIC,
        .state = STATE_VALID,
        .rev_level = 1,
        .first_ino = INO_DIR,
        .inode_size = sizeof(disk_inode_t),
        .feature_incompat = INCOMPAT_FILETYPE,
    };
    *group() = (disk_group_t){
        .block_bitmap = AT_BLOCK_BITMAP,
        .inode_bitmap = AT_INODE_BITMAP,
        .inode_table = AT_TABLE,
        .free_blocks_count = BLOCKS - AT_FREE,
        .free_inodes_count = INODES - INO_FREE + 1,
        .used_dirs_count = 2,
    };

    // the first bit is block 1, and inode 1. the bits after the end are set
    memset(block_at(AT_BLOCK_BITMAP), 0xFF, BLOCK);
    for (uint32_t block = AT_FREE; block < BLOCKS; block++)
    {
        set_bit(AT_BLOCK_BITMAP, block - 1u, false);
    }
    memset(block_at(AT_INODE_BITMAP), 0xFF, BLOCK);
    for (uint32_t inode = INO_FREE; inode <= INODES; inode++)
    {
        set_bit(AT_INODE_BITMAP, inode - 1u, false);
    }

    *inode_at(INODE_ROOT) = (disk_inode_t){.mode = MODE_DIR | 0755,
                                           .size = BLOCK,
                                           .links_count = 3,
                                           .blocks = 2,
                                           .block = {AT_ROOT}};
    uint32_t end = add_entry(AT_ROOT, 0, INODE_ROOT, ".", 2, false);
    end = add_entry(AT_ROOT, end, INODE_ROOT, "..", 2, false);
    end = add_entry(AT_ROOT, end, INO_DIR, "dir", 2, false);
    end = add_entry(AT_ROOT, end, INO_FILE, "file", 1, false);
    add_entry(AT_ROOT, end, INO_LINK, "link", 7, true);

    *inode_at(INO_DIR) = (disk_inode_t){.mode = MODE_DIR | 0755,
                                        .size = BLOCK,
                                        .links_count = 2,
                                        .blocks = 2,
                                        .block = {AT_DIR}};
    end = add_entry(AT_DIR, 0, INO_DIR, ".", 2, false);
    end = add_entry(AT_DIR, end, INODE_ROOT, "..", 2, false);
    add_entry(AT_DIR, end, INO_FILE, "hard", 1, true);

    disk_inode_t *file = inode_at(INO_FILE);
    *file = (disk_inode_t){
        .mode = MODE_FILE | 0644, .size = 12 * BLOCK + 5, .links_count = 2, .blocks = 28};
    for (uint32_t i = 0; i < DIRECT_BLOCKS; i++)
    {
        file->block[i] = AT_FILE + i;
    }
    file->block[SLOT_INDIRECT] = AT_INDIRECT;
    *(uint32_t *)block_at(AT_INDIRECT) = AT_LAST;

    disk_inode_t *link = inode_at(INO_LINK);
    *link = (disk_inode_t){.mode = MODE_SYMLINK | 0777, .size = 4, .links_count = 1};
    memcpy(link->block, "file", 4);
}

static void no_damage(void) {}

// damage that stops the check
static void bad_magic(void) { super()->magic = 0; }
static void bad_revision(void) { super()->rev_level = 2; }
static void unknown_feature(void) { super()->feature_incompat |= 0x40; }
static void bad_block_size(void) { super()->log_block_size = 9; }
static void no_blocks_per_group(void) { super()->blocks_per_group = 0; }
static void bad_fragments(void) { super()->frags_per_group = 1; }
static void bad_inode_size(void) { super()->inode_size = 100; }
static void bad_inode_count(void) { super()->inodes_count = 17; }
static void too_many_blocks(void) { super()->blocks_count = 4000; }
static void bad_descriptor(void) { group()->inode_table = 5000; }

// inodes and their blocks
static void bad_mode(void) { inode_at(INO_FILE)->mode = 0x3000; }
static void deletion_time(void) { inode_at(INO_FILE)->dtime = 1; }
static void extents_flag(void) { inode_at(INO_FILE)->flags = 0x80000; }
static void block_outside(void) { inode_at(INO_FILE)->block[3] = 70000; }
static void block_in_table(void) { inode_at(INO_FILE)->block[3] = AT_TABLE; }
static void block_shared(void) { inode_at(INO_FILE)->block[3] = AT_DIR; }
static void indirect_circle(void) { *(uint32_t *)block_at(AT_INDIRECT) = AT_INDIRECT; }
static void many_bad_blocks(void) { memset(block_at(AT_INDIRECT), 0xEE, BLOCK); }
static void block_count(void) { inode_at(INO_FILE)->blocks = 4; }
static void size_small(void) { inode_at(INO_FILE)->size = BLOCK; }
static void dir_size(void) { inode_at(INO_DIR)->size = 3 * BLOCK; }
static void link_length(void) { inode_at(INO_LINK)->size = 60; }
static void root_is_file(void) { inode_at(INODE_ROOT)->mode = MODE_FILE | 0644; }
static void double_structure(void) { group()->inode_bitmap = AT_BLOCK_BITMAP; }

static void no_link_count(void) { inode_at(INO_FILE)->links_count = 0; }
static void bad_first_inode(void) { super()->first_ino = 14; }
static void moved_table(void) { group()->inode_table = 40; }
static void file_is_pipe(void) { inode_at(INO_FILE)->mode = MODE_FIFO | 0644; }
static void file_is_link(void)
{
    // a file of one block, whose type became that of a link
    disk_inode_t *inode = inode_at(INO_LINK);
    *inode = (disk_inode_t){.mode = MODE_SYMLINK | 0644, .size = 5, .links_count = 1, .blocks = 2};
    inode->block[0] = AT_FREE;
    set_bit(AT_BLOCK_BITMAP, AT_FREE - 1, true);
}
static void link_text(void) { inode_at(INO_LINK)->size = 3; }
static void high_bits(void) { inode_at(INO_FILE)->osd2[1] = 1; }
static void bad_attributes(void) { inode_at(INO_FILE)->file_acl = 9000; }
static void link_blocks(void) { inode_at(INO_LINK)->blocks = 4; }
static void dir_without_blocks(void) { inode_at(INO_DIR)->block[0] = 0; }
static void dir_with_hole(void)
{
    // the block of the directory is now its third
    inode_at(INO_DIR)->block[2] = AT_DIR;
    inode_at(INO_DIR)->block[0] = 0;
}

// directories
static void entry_length(void) { entry_at(AT_DIR, "hard")->rec_len = 6; }
static void entry_past_end(void) { entry_at(AT_DIR, "hard")->rec_len = 2000; }
static void only_dot(void) { entry_at(AT_DIR, ".")->rec_len = BLOCK; }
static void dot_wrong(void) { entry_at(AT_DIR, ".")->inode = INO_FILE; }
static void dotdot_wrong(void) { entry_at(AT_DIR, "..")->inode = INO_DIR; }
static void entry_bad_inode(void) { entry_at(AT_ROOT, "link")->inode = 999; }
static void entry_free_inode(void) { entry_at(AT_ROOT, "link")->inode = INO_FREE; }
static void wrong_type(void) { entry_at(AT_ROOT, "link")->file_type = 1; }
static void entry_slash(void) { memcpy(entry_at(AT_ROOT, "link") + 1, "a/b\x01", 4); }
static void second_name(void) { entry_at(AT_ROOT, "file")->inode = INO_DIR; }
static void lost_dir(void) { entry_at(AT_ROOT, "dir")->inode = 0; }
static void dir_in_itself(void)
{
    entry_at(AT_ROOT, "dir")->inode = 0;
    entry_at(AT_DIR, "hard")->inode = INO_DIR;
}

// the counts
static void lost_file(void) { entry_at(AT_ROOT, "link")->inode = 0; }
static void link_count(void) { inode_at(INO_FILE)->links_count = 1; }
static void block_lost(void) { set_bit(AT_BLOCK_BITMAP, 40, true); }
static void block_not_marked(void) { set_bit(AT_BLOCK_BITMAP, AT_FILE - 1, false); }
static void inode_lost(void) { set_bit(AT_INODE_BITMAP, INO_FREE - 1, true); }
static void inode_not_marked(void) { set_bit(AT_INODE_BITMAP, INO_FILE - 1, false); }
static void bitmap_end(void) { set_bit(AT_BLOCK_BITMAP, 500, false); }
static void group_free_blocks(void) { group()->free_blocks_count++; }
static void group_dirs(void) { group()->used_dirs_count = 9; }
static void super_free_inodes(void) { super()->free_inodes_count = 0; }

typedef struct
{
    const char *name;
    void (*damage)(void);
    int preen;           // the status of -p: FSCK_REPAIRED if the repair is safe
    const char *message; // a part of the output
} case_t;

static const case_t cases[] = {
    {"no damage", no_damage, FSCK_OK, "13/16 files, 23/64 blocks"},

    {"magic", bad_magic, FSCK_FAILED, "not an ext2 file system"},
    {"revision", bad_revision, FSCK_FAILED, "unknown revision 2"},
    {"feature", unknown_feature, FSCK_FAILED, "incompat 0x42"},
    {"block size", bad_block_size, FSCK_FAILED, "damaged: the block size"},
    {"blocks per group", no_blocks_per_group, FSCK_FAILED, "damaged: the block counts"},
    {"fragments", bad_fragments, FSCK_FAILED, "damaged: the block counts"},
    {"inode size", bad_inode_size, FSCK_FAILED, "damaged: the inode size"},
    {"inode count", bad_inode_count, FSCK_FAILED, "damaged: the inode counts"},
    {"device too small", too_many_blocks, FSCK_FAILED, "but the device has only 64"},
    {"descriptor", bad_descriptor, FSCK_FAILED, "descriptor of group 0 is damaged"},

    {"mode", bad_mode, FSCK_LEFT, "Inode 12: the mode 030000 is not valid"},
    {"deletion time", deletion_time, FSCK_REPAIRED, "Inode 12: it is in use, but has a deletion"},
    {"no link count", no_link_count, FSCK_REPAIRED, "Inode 12: the link count is 0, but it has no"},
    {"first inode", bad_first_inode, FSCK_FAILED, "damaged: the inode counts"},
    {"no blocks", dir_without_blocks, FSCK_LEFT,
     "Inode 11: the directory has no block at its start"},
    {"hole", dir_with_hole, FSCK_LEFT, "Inode 11: the directory has no block at some places"},
    {"special file", file_is_pipe, FSCK_LEFT, "Inode 12: the mode 010644 is not valid"},
    {"file as link", file_is_link, FSCK_LEFT, "Inode 13: the mode 0120644 is not valid"},
    {"link text", link_text, FSCK_LEFT, "Inode 13: the symbolic link has a bad length"},
    {"ext4 fields", high_bits, FSCK_LEFT, "Inode 12: fields that must be empty have values"},
    {"attributes", bad_attributes, FSCK_LEFT, "Inode 12: the block 9000 of the extended"},
    {"link blocks", link_blocks, FSCK_REPAIRED, "Inode 13: the block count is 4, but it uses 0"},
    {"extents", extents_flag, FSCK_LEFT, "Inode 12: the flags 0x80000 are not valid"},
    {"block outside", block_outside, FSCK_LEFT, "Inode 12: block number 70000 is outside"},
    {"block in table", block_in_table, FSCK_LEFT, "Inode 12: block 5 is also used"},
    {"shared block", block_shared, FSCK_LEFT, "Inode 12: block 8 is also used"},
    {"indirect circle", indirect_circle, FSCK_LEFT, "Inode 12: block 21 is also used"},
    {"bad blocks", many_bad_blocks, FSCK_LEFT, "Inode 12: it has more bad block numbers"},
    {"block count", block_count, FSCK_REPAIRED, "Inode 12: the block count is 4, but it uses 28"},
    {"small size", size_small, FSCK_REPAIRED, "Inode 12: the size 1024 does not fit"},
    {"directory size", dir_size, FSCK_REPAIRED, "Inode 11: the size 3072 does not fit"},
    {"link length", link_length, FSCK_LEFT, "Inode 13: the symbolic link has a bad length"},
    {"root", root_is_file, FSCK_FAILED, "the root directory is not found"},
    {"structure", double_structure, FSCK_FAILED, "descriptor of group 0 is damaged"},

    {"entry length", entry_length, FSCK_LEFT, "Directory 11: the entry at byte 24 of block 0"},
    {"entry past end", entry_past_end, FSCK_LEFT, "Directory 11: the entry at byte 24 of block 0"},
    {"only a dot", only_dot, FSCK_LEFT, "Directory 11: the entry \"..\" is missing"},
    {"dot", dot_wrong, FSCK_LEFT, "Directory 11: the entry \".\" is missing or wrong"},
    {"dotdot", dotdot_wrong, FSCK_REPAIRED, "\"..\" points to inode 11, but the parent is 2"},
    {"entry inode", entry_bad_inode, FSCK_LEFT, "\"link\" has the bad inode number 999"},
    {"entry free inode", entry_free_inode, FSCK_REPAIRED,
     "\"link\" points to inode 14, which is not"},
    {"entry type", wrong_type, FSCK_REPAIRED, "\"link\" has the wrong file type"},
    {"entry name", entry_slash, FSCK_LEFT, "the name \"a/b?\" is not valid"},
    {"second name", second_name, FSCK_LEFT, "\"file\" is a second name for directory 11"},
    {"lost directory", lost_dir, FSCK_REPAIRED, "Directory 11: it has no name"},
    {"circle", dir_in_itself, FSCK_LEFT, "Directory 11: it is inside itself"},

    {"lost file", lost_file, FSCK_REPAIRED, "Inode 13: it is in use, but has no name"},
    {"link count", link_count, FSCK_REPAIRED, "Inode 12: the link count is 1, but it has 2"},
    {"lost block", block_lost, FSCK_REPAIRED,
     "1 blocks marked as used, but not in use (the first is 41)"},
    {"unmarked block", block_not_marked, FSCK_REPAIRED,
     "1 blocks in use, but marked as free (the first is 9)"},
    {"lost inode", inode_lost, FSCK_REPAIRED,
     "1 inodes marked as used, but not in use (the first is 14)"},
    {"unmarked inode", inode_not_marked, FSCK_REPAIRED,
     "1 inodes in use, but marked as free (the first is 12)"},
    {"bitmap end", bitmap_end, FSCK_REPAIRED, "the end of the bitmap of the blocks is not filled"},
    {"group blocks", group_free_blocks, FSCK_REPAIRED,
     "Group 0: the number of free blocks is 42, but 41"},
    {"group directories", group_dirs, FSCK_REPAIRED,
     "Group 0: the number of directories is 9, but 2"},
    {"free inodes", super_free_inodes, FSCK_REPAIRED,
     "Superblock: the number of free inodes is 0, but 3"},
};

/** write the image to its file. */
static void save_image(void)
{
    FILE *file = fopen(IMAGE, "wb");
    if (!file || fwrite(image, sizeof(image), 1, file) != 1)
    {
        abort();
    }
    fclose(file);
}

/** read the image back, after a repair. */
static void load_image(void)
{
    FILE *file = fopen(IMAGE, "rb");
    if (!file || fread(image, sizeof(image), 1, file) != 1)
    {
        abort();
    }
    fclose(file);
}

static char output[16384];

/** check the file of the image; the messages go to output. */
static int run_fsck(fsck_mode_t mode)
{
    FILE *out = tmpfile();
    if (!out)
    {
        abort();
    }
    fsck_t fsck;
    int status = fsck_open(&fsck, IMAGE, mode, out) ? fsck_check(&fsck) : FSCK_FAILED;
    fsck_close(&fsck);
    rewind(out);
    output[fread(output, 1, sizeof(output) - 1, out)] = '\0';
    fclose(out);
    return status;
}

/** check a status, and print the messages if it is wrong. */
static void expect(const char *name, const char *step, int status, int wanted)
{
    if (status != wanted)
    {
        printf("case \"%s\", %s: status %d, not %d\n%s", name, step, status, wanted, output);
    }
    CHECK_EQ(status, wanted);
}

static void test_case(const case_t *test)
{
    // a status of 0 or 8 is the same in all modes
    bool damaged = test->preen == FSCK_LEFT || test->preen == FSCK_REPAIRED;
    make_volume();
    test->damage();
    save_image();
    expect(test->name, "-n", run_fsck(FSCK_CHECK), damaged ? FSCK_LEFT : test->preen);
    if (!strstr(output, test->message))
    {
        printf("case \"%s\": no message \"%s\"\n%s", test->name, test->message, output);
    }
    CHECK(strstr(output, test->message));

    // the check did not change the file
    static uint8_t before[sizeof(image)];
    memcpy(before, image, sizeof(image));
    load_image();
    CHECK(memcmp(before, image, sizeof(image)) == 0);

    expect(test->name, "-p", run_fsck(FSCK_PREEN), test->preen);
    if (!damaged)
    {
        return;
    }
    load_image();
    CHECK_EQ(super()->state, test->preen == FSCK_REPAIRED ? STATE_VALID : STATE_ERROR);

    memcpy(image, before, sizeof(image));
    save_image();
    expect(test->name, "-y", run_fsck(FSCK_REPAIR), FSCK_REPAIRED);
    expect(test->name, "-n after -y", run_fsck(FSCK_CHECK), FSCK_OK);
    load_image();
    CHECK_EQ(super()->state, STATE_VALID);
}

/** damage the volume and repair it with -y. */
static void repair(void (*damage)(void))
{
    make_volume();
    damage();
    save_image();
    CHECK_EQ(run_fsck(FSCK_REPAIR), FSCK_REPAIRED);
    load_image();
}

/** what the repairs do with the files. */
static void test_results(void)
{
    // two files with one block: the second gets a copy
    repair(block_shared);
    uint32_t copy = inode_at(INO_FILE)->block[3];
    CHECK(copy != AT_DIR);
    CHECK(memcmp(block_at(copy), block_at(AT_DIR), BLOCK) == 0);

    // a file without a name goes to a new /lost+found
    repair(lost_file);
    uint32_t dir = entry_at(AT_ROOT, "lost+found")->inode;
    CHECK_EQ(inode_at(dir)->mode, MODE_DIR | 0700);
    CHECK_EQ(inode_at(dir)->links_count, 2);
    CHECK_EQ(inode_at(INODE_ROOT)->links_count, 4);
    CHECK_EQ(entry_at(inode_at(dir)->block[0], "#13")->inode, INO_LINK);

    // a directory too, and its ".." changes
    repair(lost_dir);
    dir = entry_at(AT_ROOT, "lost+found")->inode;
    CHECK_EQ(inode_at(dir)->links_count, 3);
    CHECK_EQ(entry_at(AT_DIR, "..")->inode, dir);
    CHECK_EQ(entry_at(AT_DIR, "hard")->inode, INO_FILE);

    // a damaged type or count does not cost the data of a file
    repair(bad_mode);
    CHECK_EQ(inode_at(INO_FILE)->mode, MODE_FILE | 0600);
    CHECK_EQ(inode_at(INO_FILE)->block[0], AT_FILE);
    repair(file_is_link);
    CHECK_EQ(inode_at(INO_LINK)->mode, MODE_FILE | 0600);
    CHECK_EQ(inode_at(INO_LINK)->block[0], AT_FREE);
    repair(no_link_count);
    CHECK_EQ(inode_at(INO_FILE)->links_count, 2);
    repair(link_length);
    CHECK_EQ(inode_at(INO_LINK)->size, 4);
    repair(entry_slash);
    CHECK_EQ(entry_at(AT_ROOT, "a_b\x01")->inode, INO_LINK);
}

/**
 * a volume with two groups has a copy of the superblock and of the
 * descriptors. most of its blocks are not in the image, so the file has a
 * hole between the groups.
 */
static void test_copy(void)
{
    enum
    {
        GROUP_1 = 8193, // its blocks: superblock, descriptors, 2 bitmaps, 2 of the table
        END = GROUP_1 + 100,
        FREE_0 = GROUP_1 - AT_FREE,
        FREE_1 = 100 - 6,
    };
    make_volume();
    super()->blocks_count = END;
    super()->inodes_count = 2 * INODES;
    super()->free_blocks_count = FREE_0 + FREE_1;
    super()->free_inodes_count += INODES;
    group()[0].free_blocks_count = FREE_0;
    group()[1] = (disk_group_t){.block_bitmap = GROUP_1 + 2,
                                .inode_bitmap = GROUP_1 + 3,
                                .inode_table = GROUP_1 + 4,
                                .free_blocks_count = FREE_1,
                                .free_inodes_count = INODES};
    memset(block_at(AT_BLOCK_BITMAP), 0, BLOCK);
    for (uint32_t block = 1; block < AT_FREE; block++)
    {
        set_bit(AT_BLOCK_BITMAP, block - 1u, true);
    }

    static _Alignas(8) uint8_t second[6 * BLOCK];
    memset(second, 0, sizeof(second));
    memcpy(second, super(), BLOCK);
    ((disk_superblock_t *)second)->block_group_nr = 1;
    memcpy(second + BLOCK, group(), BLOCK);
    second[2 * BLOCK] = 0x3F; // the 6 blocks, then 94 free ones
    memset(second + 2 * BLOCK + 13, 0xFF, BLOCK - 13);
    second[2 * BLOCK + 12] = 0xF0;
    memset(second + 3 * BLOCK + INODES / 8, 0xFF, BLOCK - INODES / 8);

    static void (*const damages[])(void) = {no_damage,      bad_magic,      bad_block_size,
                                            bad_inode_size, bad_descriptor, double_structure,
                                            moved_table,    root_is_file};
    static uint8_t good[sizeof(image)];
    memcpy(good, image, sizeof(image));
    for (size_t i = 0; i < sizeof(damages) / sizeof(damages[0]); i++)
    {
        memcpy(image, good, sizeof(image));
        damages[i]();
        save_image();
        FILE *file = fopen(IMAGE, "r+b");
        if (!file || fseek(file, GROUP_1 * BLOCK, SEEK_SET) != 0 ||
            fwrite(second, sizeof(second), 1, file) != 1 || ftruncate(fileno(file), END * BLOCK))
        {
            abort();
        }
        fclose(file);

        bool damaged = i > 0;
        expect("copy", "-n", run_fsck(FSCK_CHECK), damaged ? FSCK_LEFT : FSCK_OK);
        expect("copy", "-p", run_fsck(FSCK_PREEN), damaged ? FSCK_LEFT : FSCK_OK);
        expect("copy", "-y", run_fsck(FSCK_REPAIR), damaged ? FSCK_REPAIRED : FSCK_OK);
        expect("copy", "-n after -y", run_fsck(FSCK_CHECK), FSCK_OK);
        load_image();
        CHECK_EQ(entry_at(AT_ROOT, "file")->inode, INO_FILE);
        CHECK_EQ(group()->inode_table, AT_TABLE);
        CHECK_EQ(super()->block_group_nr, 0);
    }
}

int main(void)
{
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        test_case(&cases[i]);
    }
    test_results();
    test_copy();

    // the last volume stays in the directory of the test, for a look with
    // e2fsck
    return hosttest_done("fsck.ext2");
}
