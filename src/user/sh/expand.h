/**
 * @file expand.h
 * @brief Variable expansion for shell words.
 */

#pragma once

#include "sh.h"

/**
 * set the script's name ($0) and parameters ($1...).
 * @param name the name. it must stay valid.
 * @param count how many parameters.
 * @param args the parameters. they must stay valid.
 */
void params_set(char *name, int count, char **args);

/**
 * remove the first n parameters ($n+1 becomes $1).
 * @return 0, or -1 if there are fewer than n.
 */
int params_shift(int n);

/**
 * the number of parameters ($#).
 */
int params_count(void);

/**
 * the parameter n (1 is $1), or NULL if there is none.
 */
char *params_get(int n);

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
