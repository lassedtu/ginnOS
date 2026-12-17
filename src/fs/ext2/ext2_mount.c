#include "ext2_internal.h"

#ifndef EXT2_STATIC_BUFFERS
#include "kernel/memory/heap.h"
#endif

kerr_t ext2_initialize(ext2_volume_t *volume, block_device_t *disk)
{
    ext2_superblock_t sb;
    uint32_t unsupported;
    uint8_t boot_sector_buf[EXT2_SECTOR_SIZE];

    if (!volume || !disk)
    {
        return KERR_INVAL;
    }

    if (!read_abs_bytes(disk, EXT2_SUPERBLOCK_OFFSET, (uint32_t)sizeof(ext2_superblock_t), &sb, boot_sector_buf))
    {
        return KERR_IO;
    }

    if (sb.s_magic != EXT2_SUPERBLOCK_MAGIC)
    {
        return KERR_INVAL;
    }

    volume->disk = disk;
    volume->superblock = sb;
    volume->mount_state = 0;
    volume->mounted_rw = false;
    volume->read_only = true;
    volume->block_size = 1024u << sb.s_log_block_size;
    volume->inode_size = (sb.s_inode_size == 0) ? 128u : sb.s_inode_size;
    volume->first_data_block = sb.s_first_data_block;
    volume->block_count = sb.s_blocks_count;
    volume->inode_count = sb.s_inodes_count;
    volume->first_non_reserved_inode = (sb.s_first_ino == 0) ? 11u : sb.s_first_ino;
    volume->blocks_per_group = sb.s_blocks_per_group;
    volume->inodes_per_group = sb.s_inodes_per_group;
    volume->bgdt_start_block = sb.s_first_data_block + 1u;

    if (volume->block_size < 1024u || volume->block_size > EXT2_MAX_BLOCK_SIZE)
    {
        return KERR_INVAL;
    }

    if ((volume->block_size % EXT2_SECTOR_SIZE) != 0)
    {
        return KERR_INVAL;
    }

    volume->sectors_per_block = volume->block_size / EXT2_SECTOR_SIZE;
    volume->block_shift = 10u + sb.s_log_block_size;

    if (volume->inode_size > EXT2_MAX_INODE_SIZE || volume->inode_size < 128u)
    {
        return KERR_INVAL;
    }

    if (volume->blocks_per_group == 0 || volume->inodes_per_group == 0)
    {
        return KERR_INVAL;
    }

    unsupported = sb.s_feature_incompat & ~(EXT2_FEATURE_INCOMPAT_FILETYPE);
    if (unsupported != 0)
    {
        return KERR_INVAL;
    }

    volume->block_group_count = (sb.s_blocks_count - sb.s_first_data_block + sb.s_blocks_per_group - 1u) / sb.s_blocks_per_group;
    if (volume->block_group_count == 0)
    {
        return KERR_INVAL;
    }

    // allocate per-volume scratch buffers
#ifdef EXT2_STATIC_BUFFERS
    // bootloader path: use static buffers (no heap available)
    static uint8_t s_sector[EXT2_SECTOR_SIZE];
    static uint8_t s_block[EXT2_MAX_BLOCK_SIZE];
    static uint8_t s_block2[EXT2_MAX_BLOCK_SIZE];
    static uint8_t s_block3[EXT2_MAX_BLOCK_SIZE];
    static uint8_t s_block4[EXT2_MAX_BLOCK_SIZE];
    static uint8_t s_inode[EXT2_MAX_INODE_SIZE];
    static uint8_t s_bitmap[EXT2_MAX_BLOCK_SIZE];
    volume->buf_sector = s_sector;
    volume->buf_block  = s_block;
    volume->buf_block2 = s_block2;
    volume->buf_block3 = s_block3;
    volume->buf_block4 = s_block4;
    volume->buf_inode  = s_inode;
    volume->buf_bitmap = s_bitmap;
#else
    // kernel path: heap-allocate scratch buffers
    volume->buf_sector = (uint8_t *)kmalloc(EXT2_SECTOR_SIZE);
    volume->buf_block  = (uint8_t *)kmalloc(volume->block_size);
    volume->buf_block2 = (uint8_t *)kmalloc(volume->block_size);
    volume->buf_block3 = (uint8_t *)kmalloc(volume->block_size);
    volume->buf_block4 = (uint8_t *)kmalloc(volume->block_size);
    volume->buf_inode  = (uint8_t *)kmalloc(volume->inode_size);
    volume->buf_bitmap = (uint8_t *)kmalloc(volume->block_size);

    if (!volume->buf_sector || !volume->buf_block || !volume->buf_block2 ||
        !volume->buf_block3 || !volume->buf_block4 || !volume->buf_inode ||
        !volume->buf_bitmap)
    {
        return KERR_NOMEM;
    }
#endif

    return KERR_OK;
}

void (*ext2_report)(const char *message, const char *detail);

/**
 * read the superblock again: a check of the read-only volume can have
 * repaired the counts and the state. the structures must be at the same
 * places.
 */
static kerr_t reload_superblock(ext2_volume_t *volume)
{
    ext2_superblock_t sb;
    if (!read_abs_bytes(volume->disk, EXT2_SUPERBLOCK_OFFSET, (uint32_t)sizeof(sb), &sb,
                        volume->buf_sector))
    {
        return KERR_IO;
    }
    const ext2_superblock_t *old = &volume->superblock;
    if (sb.s_magic != EXT2_SUPERBLOCK_MAGIC || sb.s_blocks_count != old->s_blocks_count ||
        sb.s_inodes_count != old->s_inodes_count ||
        sb.s_first_data_block != old->s_first_data_block ||
        sb.s_log_block_size != old->s_log_block_size ||
        sb.s_blocks_per_group != old->s_blocks_per_group ||
        sb.s_inodes_per_group != old->s_inodes_per_group ||
        sb.s_inode_size != old->s_inode_size)
    {
        return KERR_INVAL;
    }
    volume->superblock = sb;
    return KERR_OK;
}

/** report a volume that needs a check. */
static void report_state(const ext2_superblock_t *sb)
{
    if (!ext2_report)
    {
        return;
    }
    if (!(sb->s_state & EXT2_VALID_FS))
    {
        ext2_report("ext2: the file system was not unmounted cleanly; run fsck", NULL);
    }
    else if (sb->s_state & EXT2_ERROR_FS)
    {
        ext2_report("ext2: the file system has errors; run fsck", NULL);
    }
    // a negative maximum (mke2fs gives -1) turns the count off, as Linux
    else if ((int16_t)sb->s_max_mnt_count > 0 && sb->s_mnt_count >= (uint16_t)sb->s_max_mnt_count)
    {
        ext2_report("ext2: the file system reached its maximum mount count; run fsck", NULL);
    }
}

kerr_t ext2_mount_rw(ext2_volume_t *volume)
{
    if (!volume->read_only)
    {
        return KERR_OK;
    }
    kerr_t err = reload_superblock(volume);
    if (kerr_failed(err))
    {
        return err;
    }

    ext2_superblock_t *sb = &volume->superblock;
    report_state(sb);
    // also an error that the driver found while the volume was read-only
    volume->mount_state = sb->s_state | (volume->mount_state & EXT2_ERROR_FS);
    if (sb->s_max_mnt_count == 0)
    {
        sb->s_max_mnt_count = EXT2_DFL_MAX_MNT_COUNT;
    }
    sb->s_mnt_count++;
    sb->s_mtime = ext2_now();
    sb->s_state &= (uint16_t)~EXT2_VALID_FS;
    if (!write_superblock(volume))
    {
        return KERR_IO; // it stays read-only
    }
    volume->mounted_rw = true;
    volume->read_only = false;
    return KERR_OK;
}

kerr_t ext2_unmount(ext2_volume_t *volume)
{
    volume->read_only = true;
    if (!volume->mounted_rw)
    {
        return KERR_OK;
    }
    volume->mounted_rw = false;
    volume->superblock.s_state = volume->mount_state;
    return write_superblock(volume) ? KERR_OK : KERR_IO;
}

void ext2_error(ext2_volume_t *volume, const char *what)
{
    if (ext2_report)
    {
        ext2_report("ext2: damaged data, run fsck:", what);
    }
    volume->mount_state |= EXT2_ERROR_FS;
    if (volume->mounted_rw && !(volume->superblock.s_state & EXT2_ERROR_FS))
    {
        // the bootloader never mounts for writes, so it never writes here
        volume->superblock.s_state |= EXT2_ERROR_FS;
        write_superblock(volume);
    }
    if (volume->mounted_rw && !volume->read_only &&
        (volume->superblock.s_errors == EXT2_ERRORS_RO ||
         volume->superblock.s_errors == EXT2_ERRORS_PANIC))
    {
        volume->read_only = true;
        if (ext2_report)
        {
            ext2_report("ext2: the file system is now read-only", NULL);
        }
    }
}
