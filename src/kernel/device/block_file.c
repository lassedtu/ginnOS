#include "block_file.h"

#include "common/memory.h"
#include "drivers/disk/block_device.h"
#include "kernel/memory/heap.h"

#define SECTOR_SIZE  512u
#define SECTOR_SHIFT 9u

// sectors for one request to the driver
#define CHUNK_SECTORS 8u
#define CHUNK_SIZE    (CHUNK_SECTORS * SECTOR_SIZE)

static uint64_t block_file_size(device_t *dev)
{
    const block_device_t *block = dev->driver_data;
    if (block->bytes_per_block != SECTOR_SIZE)
    {
        return 0;
    }
    return (uint64_t)block->total_blocks << SECTOR_SHIFT;
}

static uint32_t block_file_read(device_t *dev, uint64_t offset, void *buf, uint32_t len)
{
    uint64_t size = block_file_size(dev);
    if (offset >= size)
    {
        return 0;
    }
    if (len > size - offset)
    {
        len = (uint32_t)(size - offset);
    }

    // buf can be user memory, and a copy to it can cause a page fault. the
    // driver holds a lock, so it gets kernel memory and the copy is here
    uint8_t *chunk = kmalloc(CHUNK_SIZE);
    if (!chunk)
    {
        return 0;
    }

    uint32_t done = 0;
    while (done < len)
    {
        uint32_t skip = (uint32_t)(offset & (SECTOR_SIZE - 1u));
        uint32_t bytes = len - done;
        if (bytes > CHUNK_SIZE - skip)
        {
            bytes = CHUNK_SIZE - skip;
        }
        uint8_t sectors = (uint8_t)((skip + bytes + SECTOR_SIZE - 1u) >> SECTOR_SHIFT);
        if (!block_device_read(dev->driver_data, (uint32_t)(offset >> SECTOR_SHIFT), sectors,
                               chunk))
        {
            break;
        }
        memcpy((uint8_t *)buf + done, chunk + skip, bytes);
        done += bytes;
        offset += bytes;
    }

    kfree(chunk);
    return done;
}

const device_ops_t block_file_ops = {
    .read = block_file_read,
    .size = block_file_size,
};
