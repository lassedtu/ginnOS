/**
 * @file signature.c
 * @brief librat: check the signature of the package index with the
 *        public keys of the image.
 *
 * the signature is ECDSA with the curve P-256 over the SHA-256 of the
 * data, in DER, as "openssl dgst -sha256 -sign" writes it. the keys are
 * PEM files in <root>/etc/rat/keys. a signature is good when one of the
 * keys verifies it.
 */

#include "internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <mbedtls/ecp.h>
#include <mbedtls/pk.h>

#include "sha2.h"

/** the largest key file */
#define KEY_FILE_MAX 8192

/** true if the name ends in ".pem" */
static bool is_pem(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && strcmp(name + n - 4, ".pem") == 0;
}

/**
 * check the signature with one key file.
 * @return 1 if the key verifies it, 0 if not, -1 if the key file is bad.
 */
static int check_with_key(const char *path, const uint8_t hash[32], const uint8_t *signature,
                          size_t signature_size)
{
    size_t size;
    char *pem = rat_read_file(path, KEY_FILE_MAX, &size);
    if (!pem)
    {
        return -1;
    }
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    // mbedtls needs the size with the '\0' at the end of a PEM text
    int result = -1;
    if (mbedtls_pk_parse_public_key(&pk, (const unsigned char *)pem, size + 1) == 0 &&
        mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECDSA) &&
        mbedtls_ecp_keypair_get_group_id(mbedtls_pk_ec(pk)) == MBEDTLS_ECP_DP_SECP256R1)
    {
        result = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, 32, signature,
                                   signature_size) == 0;
    }
    mbedtls_pk_free(&pk);
    free(pem);
    return result;
}

int rat_signature_check(const rat_t *rat, const void *data, size_t size, const void *signature,
                        size_t signature_size, rat_error_t *err)
{
    uint8_t hash[32];
    SHA2_CTX ctx;
    SHA256Init(&ctx);
    SHA256Update(&ctx, data, size);
    SHA256Final(hash, &ctx);

    char *folder = rat_path(rat, RAT_KEYS_DIR);
    if (!folder)
    {
        return rat_fail(err, "out of memory");
    }
    DIR *dir = opendir(folder);
    if (!dir)
    {
        int e = errno;
        free(folder);
        return rat_fail(err, "cannot read the keys in /" RAT_KEYS_DIR ": %s", strerror(e));
    }

    int keys = 0;
    bool good = false;
    struct dirent *entry;
    while (!good && (entry = readdir(dir)) != NULL)
    {
        if (!is_pem(entry->d_name))
        {
            continue;
        }
        size_t n = strlen(folder) + strlen(entry->d_name) + 2;
        char *path = malloc(n);
        if (!path)
        {
            break;
        }
        snprintf(path, n, "%s/%s", folder, entry->d_name);
        int checked = check_with_key(path, hash, signature, signature_size);
        free(path);
        if (checked >= 0)
        {
            keys++;
            good = checked == 1;
        }
    }
    closedir(dir);
    free(folder);

    if (good)
    {
        return 0;
    }
    if (keys == 0)
    {
        return rat_fail(err, "there is no usable P-256 public key in /" RAT_KEYS_DIR);
    }
    return rat_fail(err, "the signature is not correct for any key in /" RAT_KEYS_DIR);
}
