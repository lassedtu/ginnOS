#pragma once

/**
 * @file atomic.h
 * @brief atomic operations on 32-bit and 64-bit words, for counters and
 *        flags that need no lock (reference counts, statistics). each
 *        operation is one locked instruction and a full barrier, as
 *        Linux's atomic_t operations that return a value.
 */

#include "common/stdint.h"

/**
 * add one to a counter.
 * @param word the counter.
 */
static inline void atomic_inc(volatile uint32_t *word)
{
    __atomic_fetch_add(word, 1, __ATOMIC_SEQ_CST);
}

/**
 * subtract one from a counter.
 * @param word the counter.
 * @return true if the counter is now 0 (the last reference went).
 */
static inline bool atomic_dec_and_test(volatile uint32_t *word)
{
    return __atomic_sub_fetch(word, 1, __ATOMIC_SEQ_CST) == 0;
}

/**
 * put a new value in a 64-bit word.
 * @param word the word.
 * @param value the new value.
 * @return the old value.
 */
static inline uint64_t atomic_xchg64(volatile uint64_t *word, uint64_t value)
{
    return __atomic_exchange_n(word, value, __ATOMIC_SEQ_CST);
}

/**
 * change a 64-bit word only if it still has the expected value.
 * @param word the word.
 * @param expected the value the caller saw.
 * @param value the new value.
 * @return true if the word had the expected value and now has the new one.
 */
static inline bool atomic_cmpxchg64(volatile uint64_t *word, uint64_t expected, uint64_t value)
{
    return __atomic_compare_exchange_n(word, &expected, value, false, __ATOMIC_SEQ_CST,
                                       __ATOMIC_SEQ_CST);
}

/**
 * read a 64-bit word in one access (on i686 too, where a plain read is
 * two 32-bit reads).
 * @param word the word.
 * @return its value.
 */
static inline uint64_t atomic_read64(const volatile uint64_t *word)
{
    return __atomic_load_n(word, __ATOMIC_SEQ_CST);
}
