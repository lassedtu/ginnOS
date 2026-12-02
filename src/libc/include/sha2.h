#pragma once

/**
 * @file sha2.h
 * @brief SHA-256 (FIPS 180-4) in steps, for data that does not fit in
 *        memory at one time. the names are the ones of the BSD sha2.h.
 *        ginnOS has SHA-256 only, not SHA-384 or SHA-512.
 *
 * usage:
 *
 *     SHA2_CTX ctx;
 *     SHA256Init(&ctx);
 *     SHA256Update(&ctx, part, part_length); // as many times as needed
 *     SHA256Final(digest, &ctx);
 *
 * for data in one buffer, sha256() in crypt.h does the three steps.
 */

#include <stddef.h>
#include <stdint.h>

#define SHA256_BLOCK_LENGTH        64
#define SHA256_DIGEST_LENGTH       32
#define SHA256_DIGEST_STRING_LENGTH (SHA256_DIGEST_LENGTH * 2 + 1)

/** the state of a SHA-256 calculation. its fields are private. */
typedef struct
{
    uint32_t h[8];
    uint64_t length; // bytes added
    uint8_t block[SHA256_BLOCK_LENGTH];
    size_t used;     // bytes in block
} SHA2_CTX;

/** start a new calculation in ctx. */
void SHA256Init(SHA2_CTX *ctx);

/** add length bytes of data. */
void SHA256Update(SHA2_CTX *ctx, const void *data, size_t length);

/**
 * finish the calculation and write the digest. ctx must get SHA256Init
 * again before it is used for new data.
 */
void SHA256Final(uint8_t digest[SHA256_DIGEST_LENGTH], SHA2_CTX *ctx);
