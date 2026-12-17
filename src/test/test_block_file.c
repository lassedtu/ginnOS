#include "ktest.h"

#include "common/memory.h"
#include "common/string.h"
#include "kernel/device/block_file.h"
#include "kernel/memory/heap.h"
#include "kernel/vfs/stat.h"
#include "kernel/vfs/vfs.h"

#define RAM_BYTES (20u * 512u)

// on the heap: the i686 test kernel must end below the EBDA
static uint8_t *ram;
static uint32_t bad_sector; // a read that has this sector fails

static bool ram_read(block_device_t *device, uint32_t start, uint8_t count, void *dest)
{
    (void)device;
    if (bad_sector >= start && bad_sector < start + count)
    {
        return false;
    }
    memcpy(dest, ram + start * 512u, count * 512u);
    return true;
}

KTEST(block_file_reads_at_any_offset)
{
    ram = kmalloc(RAM_BYTES);
    uint8_t *out = kmalloc(RAM_BYTES);
    KEXPECT(ram != NULL && out != NULL);
    if (!ram || !out)
    {
        kfree(ram);
        kfree(out);
        return;
    }
    for (uint32_t i = 0; i < RAM_BYTES; i++)
    {
        ram[i] = (uint8_t)(i * 7u + (i >> 8));
    }
    block_device_t block = {
        .bytes_per_block = 512, .total_blocks = RAM_BYTES / 512u, .read_blocks = ram_read};
    device_t dev = {.name = "ram", .driver_data = &block};
    bad_sector = UINT32_MAX;

    KEXPECT(block_file_ops.size(&dev) == RAM_BYTES);
    KEXPECT_EQ(block_file_ops.read(&dev, 0, out, RAM_BYTES), RAM_BYTES);
    KEXPECT(memcmp(out, ram, RAM_BYTES) == 0);

    // not aligned, over more than one request to the driver
    KEXPECT_EQ(block_file_ops.read(&dev, 1021, out, 5003), 5003);
    KEXPECT(memcmp(out, ram + 1021, 5003) == 0);

    // the end of the device cuts the read, and there is nothing after it
    KEXPECT_EQ(block_file_ops.read(&dev, RAM_BYTES - 3, out, 100), 3);
    KEXPECT_EQ(block_file_ops.read(&dev, RAM_BYTES, out, 1), 0);
    KEXPECT_EQ(block_file_ops.read(&dev, UINT64_MAX, out, 1), 0);

    // a read error ends the read after the good data
    bad_sector = 9;
    KEXPECT_EQ(block_file_ops.read(&dev, 0, out, RAM_BYTES), 8 * 512);

    kfree(ram);
    kfree(out);
}

KTEST(disk_nodes_are_for_root_only)
{
    vfs_stat_t st;
    KEXPECT(kerr_ok(vfs_stat("/dev/hda1", &st)));
    KEXPECT_EQ(st.mode, S_IFBLK | 0600);
    KEXPECT(kerr_ok(vfs_stat("/dev/null", &st)));
    KEXPECT_EQ(st.mode, S_IFCHR | 0666);

    // the ext2 magic number, in the superblock of the root
    vfs_file_t file;
    uint16_t magic = 0;
    KEXPECT(kerr_ok(vfs_open("/dev/hda1", &file)));
    KEXPECT(vfs_lseek(&file, 1024 + 56, VFS_SEEK_SET) == 1024 + 56);
    KEXPECT_EQ(vfs_read(&file, sizeof(magic), &magic), sizeof(magic));
    KEXPECT_EQ(magic, 0xEF53);
    vfs_close(&file);
}
