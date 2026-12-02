/**
 * @file signature_test.c
 * @brief the rat tests: the signature check of the index, with the test
 *        keys in keys/. a good signature, a changed byte in the data or
 *        the signature, a wrong key, a key of another curve, no keys.
 */

#include "hosttest.h"
#include "internal.h"
#include "signer.h"
#include "testutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/** copy a key file of keys/ into the keys folder of the test root */
static void add_key(const char *name)
{
    char rel[128];
    snprintf(rel, sizeof(rel), "keys/%s", name);
    size_t size;
    char *text = rat_read_file(source_path(rel), 8192, &size);
    CHECK(text != NULL);
    if (text)
    {
        snprintf(rel, sizeof(rel), "root/" RAT_KEYS_DIR "/%s", name);
        write_text(at(rel), text);
        free(text);
    }
}

/** a new test root with an empty keys folder */
static void new_key_root(void)
{
    new_root();
    rat_mkdirs(at("root/" RAT_KEYS_DIR), 0755);
}

/** check data and a signature on the test root */
static int check(const char *data, size_t size, const uint8_t *signature, size_t signature_size,
                 rat_error_t *err)
{
    rat_t *rat = rat_open(at("root"), false, err);
    if (!rat)
    {
        return -2;
    }
    int result = rat_signature_check(rat, data, size, signature, signature_size, err);
    rat_close(rat);
    return result;
}

void test_signatures(void)
{
    static const char data[] = "sequence = 1\n[lua]\nversion = 5.4.9\n";
    size_t size = strlen(data);
    uint8_t signature[SIGNER_MAX];
    size_t signature_size = signer_sign(source_path("keys/test-private.pem"), data, size,
                                        signature);
    CHECK(signature_size > 0);
    rat_error_t err;

    // the right key
    new_key_root();
    add_key("test-public.pem");
    CHECK(check(data, size, signature, signature_size, &err) == 0);

    // a changed byte in the data, and in the signature
    char changed[sizeof(data)];
    memcpy(changed, data, sizeof(data));
    changed[11] = '2';
    CHECK(check(changed, size, signature, signature_size, &err) == -1 &&
          contains(err.message, "not correct"));
    uint8_t bad[SIGNER_MAX];
    memcpy(bad, signature, signature_size);
    bad[signature_size - 1] ^= 0x01;
    CHECK(check(data, size, bad, signature_size, &err) == -1);
    CHECK(check(data, size, signature, 0, &err) == -1);
    CHECK(check(data, size - 1, signature, signature_size, &err) == -1);

    // another key only, then both keys
    new_key_root();
    add_key("other-public.pem");
    CHECK(check(data, size, signature, signature_size, &err) == -1 &&
          contains(err.message, "not correct"));
    add_key("test-public.pem");
    CHECK(check(data, size, signature, signature_size, &err) == 0);

    // a key of another curve, a file that is not a key, and a key that is
    // not a .pem file: none is usable
    new_key_root();
    add_key("p384-public.pem");
    write_text(at("root/" RAT_KEYS_DIR "/junk.pem"), "not a key\n");
    char rel[128];
    snprintf(rel, sizeof(rel), "root/" RAT_KEYS_DIR "/test-public.txt");
    size_t key_size;
    char *key = rat_read_file(source_path("keys/test-public.pem"), 8192, &key_size);
    if (key)
    {
        write_text(at(rel), key);
        free(key);
    }
    CHECK(check(data, size, signature, signature_size, &err) == -1 &&
          contains(err.message, "no usable P-256"));

    // no keys folder
    new_root();
    CHECK(check(data, size, signature, signature_size, &err) == -1 &&
          contains(err.message, "cannot read the keys"));
}
