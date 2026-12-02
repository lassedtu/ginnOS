#pragma once

/**
 * @file signer.h
 * @brief the rat tests: sign data with the test key (keys/test-private.pem),
 *        as tools/rat/sign.sh signs the index with the real key.
 */

#include <stddef.h>
#include <stdint.h>

/** the largest DER signature of P-256 */
#define SIGNER_MAX 80

/**
 * sign data: ECDSA P-256 over its SHA-256, in DER.
 * @param key_path a private key in PEM.
 * @return the size of the signature, or 0 when signing fails.
 */
size_t signer_sign(const char *key_path, const void *data, size_t size,
                   uint8_t signature[SIGNER_MAX]);
