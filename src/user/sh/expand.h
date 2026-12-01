/**
 * @file expand.h
 * @brief Variable expansion for shell words.
 */

#pragma once

#include "sh.h"

/**
 * free the room of the words expanded before. call it before the words
 * of the next command are expanded.
 */
void expand_reset(void);

/**
 * replace the variables in a word ($NAME, ${NAME}, $?, $$, $!).
 * @param word the word, without its quotes.
 * @return the word itself when it has no $, else the expanded copy (valid
 *         until expand_reset), or NULL when the expanded words of the
 *         command do not fit.
 */
char *expand_word(char *word);
