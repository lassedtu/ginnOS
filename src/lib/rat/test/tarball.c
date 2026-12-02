/**
 * @file tarball.c
 * @brief the ustar writer of the librat tests.
 */

#include "tarball.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void tb_checksum(uint8_t block[TB_BLOCK])
{
    memset(block + 148, ' ', 8);
    unsigned sum = 0;
    for (int i = 0; i < TB_BLOCK; i++)
    {
        sum += block[i];
    }
    snprintf((char *)block + 148, 8, "%06o", sum);
    block[155] = ' ';
}

void tb_header(uint8_t block[TB_BLOCK], const char *name, char type, unsigned mode,
               uint64_t size, const char *link)
{
    memset(block, 0, TB_BLOCK);
    size_t length = strlen(name);
    if (length <= 100)
    {
        memcpy(block, name, length);
    }
    else
    {
        // the prefix is the part before a '/' that leaves at most 100 bytes
        // for the name and at most 155 for the prefix
        size_t cut = length - 101;
        while (cut < length && (name[cut] != '/' || cut > 155))
        {
            cut++;
        }
        if (cut >= length)
        {
            fprintf(stderr, "tarball: %s cannot be split into a ustar name\n", name);
            abort();
        }
        memcpy(block + 345, name, cut);
        memcpy(block, name + cut + 1, length - cut - 1);
    }
    snprintf((char *)block + 100, 8, "%07o", mode);
    snprintf((char *)block + 108, 8, "%07o", 0);
    snprintf((char *)block + 116, 8, "%07o", 0);
    snprintf((char *)block + 124, 12, "%011llo", (unsigned long long)size);
    snprintf((char *)block + 136, 12, "%011o", 0);
    block[156] = (uint8_t)type;
    if (link)
    {
        memcpy(block + 157, link, strlen(link) < 100 ? strlen(link) : 100);
    }
    memcpy(block + 257, "ustar", 6);
    memcpy(block + 263, "00", 2);
    tb_checksum(block);
}

gzFile tb_open(const char *path)
{
    return gzopen(path, "wb");
}

void tb_raw(gzFile gz, const uint8_t block[TB_BLOCK], const void *data, size_t size)
{
    gzwrite(gz, block, TB_BLOCK);
    if (size > 0)
    {
        gzwrite(gz, data, (unsigned)size);
        static const uint8_t zeros[TB_BLOCK];
        size_t padding = (TB_BLOCK - size % TB_BLOCK) % TB_BLOCK;
        if (padding)
        {
            gzwrite(gz, zeros, (unsigned)padding);
        }
    }
}

void tb_member(gzFile gz, const char *name, char type, unsigned mode, const void *data,
               size_t size, const char *link)
{
    uint8_t block[TB_BLOCK];
    tb_header(block, name, type, mode, size, link);
    tb_raw(gz, block, data, size);
}

void tb_close(gzFile gz)
{
    static const uint8_t zeros[2 * TB_BLOCK];
    gzwrite(gz, zeros, sizeof(zeros));
    gzclose(gz);
}
