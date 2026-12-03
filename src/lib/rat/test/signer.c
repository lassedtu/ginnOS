/**
 * @file signer.c
 * @brief the rat tests: sign data with a private key, with mbedtls.
 */

#include "signer.h"

#include <string.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>

size_t signer_sign(const char *key_path, const void *data, size_t size,
                   uint8_t signature[SIGNER_MAX])
{
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_pk_context pk;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_pk_init(&pk);

    uint8_t hash[32];
    size_t length = 0;
    static const unsigned char personal[] = "rat test signer";
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, personal,
                              sizeof(personal)) == 0 &&
        mbedtls_pk_parse_keyfile(&pk, key_path, NULL, mbedtls_ctr_drbg_random, &drbg) == 0 &&
        mbedtls_sha256(data, size, hash, 0) == 0 &&
        mbedtls_pk_sign(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), signature, SIGNER_MAX,
                        &length, mbedtls_ctr_drbg_random, &drbg) != 0)
    {
        length = 0;
    }
    mbedtls_pk_free(&pk);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return length;
}
