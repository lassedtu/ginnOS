/**
 * @file crypt.c
 * @brief the SHA-crypt "$5$" password scheme (Ulrich Drepper's
 *        specification, as in glibc), on the SHA-256 of sha2.c.
 *
 * this file uses only the standard C headers, so the host tests build it
 * with the host's libc and compare it with "openssl passwd -5".
 */

#include "crypt.h"
#include "sha2.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SALT_MAX       16
#define ROUNDS_DEFAULT 5000
#define ROUNDS_MIN     1000
#define ROUNDS_MAX     999999999UL

static const char b64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

/** n characters of the 24 bits b2 b1 b0, the low bits first */
static char *put64(char *out, uint8_t b2, uint8_t b1, uint8_t b0, int n)
{
    uint32_t w = (uint32_t)b2 << 16 | (uint32_t)b1 << 8 | b0;
    while (n-- > 0)
    {
        *out++ = b64[w & 0x3f];
        w >>= 6;
    }
    return out;
}

/** add a digest again and again to make length bytes */
static void add_repeated(SHA2_CTX *s, const uint8_t digest[32], size_t length)
{
    for (; length > 32; length -= 32)
        SHA256Update(s, digest, 32);
    SHA256Update(s, digest, length);
}

char *crypt(const char *key, const char *setting)
{
    static char out[3 + 17 + SALT_MAX + 1 + 43 + 1];
    if (!key || !setting || strncmp(setting, "$5$", 3) != 0)
        return NULL;
    const char *salt = setting + 3;
    unsigned long rounds = ROUNDS_DEFAULT;
    bool custom = false;
    if (strncmp(salt, "rounds=", 7) == 0)
    {
        char *end;
        rounds = strtoul(salt + 7, &end, 10);
        if (*end != '$')
            return NULL;
        rounds = rounds < ROUNDS_MIN ? ROUNDS_MIN : rounds > ROUNDS_MAX ? ROUNDS_MAX : rounds;
        custom = true;
        salt = end + 1;
    }
    size_t salt_length = strcspn(salt, "$");
    salt_length = salt_length > SALT_MAX ? SALT_MAX : salt_length;
    size_t key_length = strlen(key);

    // B: key, salt, key
    SHA2_CTX s;
    uint8_t b[32];
    SHA256Init(&s);
    SHA256Update(&s, key, key_length);
    SHA256Update(&s, salt, salt_length);
    SHA256Update(&s, key, key_length);
    SHA256Final(b, &s);

    // A: key, salt, B for each byte of the key, then B or the key for each bit
    uint8_t a[32];
    SHA256Init(&s);
    SHA256Update(&s, key, key_length);
    SHA256Update(&s, salt, salt_length);
    add_repeated(&s, b, key_length);
    for (size_t n = key_length; n > 0; n >>= 1)
    {
        if (n & 1)
            SHA256Update(&s, b, 32);
        else
            SHA256Update(&s, key, key_length);
    }
    SHA256Final(a, &s);

    // P: the key hashed key_length times, as long as the key
    uint8_t dp[32];
    SHA256Init(&s);
    for (size_t i = 0; i < key_length; i++)
        SHA256Update(&s, key, key_length);
    SHA256Final(dp, &s);
    uint8_t *p = malloc(key_length ? key_length : 1);
    if (!p)
        return NULL;
    for (size_t i = 0; i < key_length; i++)
        p[i] = dp[i % 32];

    // S: the salt hashed 16 + A[0] times, as long as the salt
    uint8_t ds[32];
    SHA256Init(&s);
    for (int i = 0; i < 16 + a[0]; i++)
        SHA256Update(&s, salt, salt_length);
    SHA256Final(ds, &s);
    uint8_t sb[SALT_MAX];
    for (size_t i = 0; i < salt_length; i++)
        sb[i] = ds[i];

    // the rounds: A again and again with P and S
    for (unsigned long r = 0; r < rounds; r++)
    {
        SHA256Init(&s);
        if (r & 1)
            SHA256Update(&s, p, key_length);
        else
            SHA256Update(&s, a, 32);
        if (r % 3)
            SHA256Update(&s, sb, salt_length);
        if (r % 7)
            SHA256Update(&s, p, key_length);
        if (r & 1)
            SHA256Update(&s, a, 32);
        else
            SHA256Update(&s, p, key_length);
        SHA256Final(a, &s);
    }
    memset(p, 0, key_length);
    free(p);

    char *o = out;
    o += sprintf(o, "$5$");
    if (custom)
        o += sprintf(o, "rounds=%lu$", rounds);
    memcpy(o, salt, salt_length);
    o += salt_length;
    *o++ = '$';
    static const uint8_t order[10][3] = {{0, 10, 20},  {21, 1, 11}, {12, 22, 2}, {3, 13, 23},
                                         {24, 4, 14},  {15, 25, 5}, {6, 16, 26}, {27, 7, 17},
                                         {18, 28, 8},  {9, 19, 29}};
    for (int i = 0; i < 10; i++)
        o = put64(o, a[order[i][0]], a[order[i][1]], a[order[i][2]], 4);
    o = put64(o, 0, a[31], a[30], 3);
    *o = '\0';

    // no copy of the key's hashes stays on the stack
    memset(b, 0, sizeof(b));
    memset(dp, 0, sizeof(dp));
    return out;
}

int crypt_verify(const char *key, const char *hash)
{
    if (!hash)
        return 0;
    const char *made = crypt(key, hash);
    if (!made)
        return 0;
    size_t length = strlen(made);
    if (strlen(hash) != length)
        return 0;
    unsigned char differ = 0;
    for (size_t i = 0; i < length; i++)
        differ |= (unsigned char)(made[i] ^ hash[i]);
    return differ == 0;
}

static uint64_t cycles(void)
{
#if defined(__i386__) || defined(__x86_64__)
    uint32_t low;
    uint32_t high;
    __asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
    return (uint64_t)high << 32 | low;
#else
    return (uint64_t)clock();
#endif
}

char *crypt_new(const char *key, const void *seed, size_t seed_length)
{
    struct
    {
        uint64_t cycles;
        int64_t time;
        int32_t pid;
        uintptr_t stack;
    } mix = {cycles(), (int64_t)time(NULL), (int32_t)getpid(), (uintptr_t)&mix};
    SHA2_CTX s;
    uint8_t digest[32];
    SHA256Init(&s);
    SHA256Update(&s, &mix, sizeof(mix));
    if (seed && seed_length)
        SHA256Update(&s, seed, seed_length);
    SHA256Final(digest, &s);

    char setting[3 + SALT_MAX + 2] = "$5$";
    for (int i = 0; i < SALT_MAX; i++)
        setting[3 + i] = b64[digest[i] & 0x3f];
    setting[3 + SALT_MAX] = '$';
    setting[3 + SALT_MAX + 1] = '\0';
    return crypt(key, setting);
}
