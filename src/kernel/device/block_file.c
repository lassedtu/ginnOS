#include "block_file.h"

#include "common/memory.h"
#include "drivers/disk/block_device.h"
#include "kernel/memory/heap.h"
#include "kernel/sync/mutex.h"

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

// one write at a time: a write of a part of a sector reads the sector, and
// another write to the same sector in between would be lost
static mutex_t write_lock = MUTEX_INIT;

/** the part of a transfer that goes to the driver in one request. */
typedef struct
{
    uint32_t sector;
    uint8_t sectors;
    uint32_t skip;  // the bytes before the data in the first sector
    uint32_t bytes; // the data
} request_t;

/** the first request of a transfer of len bytes (not 0) at offset. */
static request_t next_request(uint64_t offset, uint32_t len)
{
    request_t request;
    request.sector = (uint32_t)(offset >> SECTOR_SHIFT);
    request.skip = (uint32_t)(offset & (SECTOR_SIZE - 1u));
    uint32_t room = CHUNK_SIZE - request.skip;
    request.bytes = len < room ? len : room;
    request.sectors =
        (uint8_t)((request.skip + request.bytes + SECTOR_SIZE - 1u) >> SECTOR_SHIFT);
    return request;
}

/** cut a length at the end of the device. */
static uint32_t clamp_length(device_t *dev, uint64_t offset, uint32_t len)
{
    uint64_t size = block_file_size(dev);
    if (offset >= size)
    {
        return 0;
    }
    return len > size - offset ? (uint32_t)(size - offset) : len;
}

static uint32_t block_file_read(device_t *dev, uint64_t offset, void *buf, uint32_t len)
{
    len = clamp_length(dev, offset, len);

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
        request_t request = next_request(offset + done, len - done);
        if (!block_device_read(dev->driver_data, request.sector, request.sectors, chunk))
        {
            break;
        }
        memcpy((uint8_t *)buf + done, chunk + request.skip, request.bytes);
        done += request.bytes;
    }

    kfree(chunk);
    return done;
}

static uint32_t block_file_write(device_t *dev, uint64_t offset, const void *buf, uint32_t len)
{
    len = clamp_length(dev, offset, len);
    uint8_t *chunk = kmalloc(CHUNK_SIZE); // as for a read
    if (!chunk)
    {
        return 0;
    }

    mutex_lock(&write_lock);
    uint32_t done = 0;
    while (done < len)
    {
        request_t request = next_request(offset + done, len - done);
        bool whole = request.skip == 0 && request.bytes % SECTOR_SIZE == 0;
        if (!whole &&
            !block_device_read(dev->driver_data, request.sector, request.sectors, chunk))
        {
            break;
        }
        memcpy(chunk + request.skip, (const uint8_t *)buf + done, request.bytes);
        if (!block_device_write(dev->driver_data, request.sector, request.sectors, chunk))
        {
            break;
        }
        done += request.bytes;
    }
    mutex_unlock(&write_lock);

    kfree(chunk);
    return done;
}

static kerr_t block_file_fsync(device_t *dev)
{
    return block_device_flush(dev->driver_data) ? KERR_OK : KERR_IO;
}

const device_ops_t block_file_ops = {
    .read = block_file_read,
    .write = block_file_write,
    .size = block_file_size,
    .fsync = block_file_fsync,
};
