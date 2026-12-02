#pragma once

/**
 * @file tarball.h
 * @brief a small ustar writer for the librat tests. it writes good
 *        archives, and bad ones: a test can change a header before it is
 *        written.
 */

#include <stddef.h>
#include <stdint.h>
#include <zlib.h>

#define TB_BLOCK 512

/**
 * make a ustar header. a name longer than 100 bytes goes partly into the
 * prefix field.
 * @param type '0' a file, '5' a folder, '2' a link, or another type.
 * @param link the link target, or NULL.
 */
void tb_header(uint8_t block[TB_BLOCK], const char *name, char type, unsigned mode,
               uint64_t size, const char *link);

/** write the checksum field again after a change to a header */
void tb_checksum(uint8_t block[TB_BLOCK]);

/** open a gzip file to write. @return the file, or NULL */
gzFile tb_open(const char *path);

/** write a header block as it is, then the data and the padding */
void tb_raw(gzFile gz, const uint8_t block[TB_BLOCK], const void *data, size_t size);

/** write a member with a correct header */
void tb_member(gzFile gz, const char *name, char type, unsigned mode, const void *data,
               size_t size, const char *link);

/** write the two zero blocks of the end, and close */
void tb_close(gzFile gz);
