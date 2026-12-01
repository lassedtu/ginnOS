/**
 * @file tokenizer.c
 * @brief Tokenizer for shell input.
 *
 * the tokenizer splits a line into words and operators, and removes
 * quotes and escapes from the words:
 * - double quotes: "hello world" is one word, with its spaces
 * - single quotes: 'hello world' is one word, fully literal (a $ in it
 *   is not expanded)
 * - backslash: \<space>, \\, \" give the next character literally
 * - quotes in a word: foo"bar baz"qux is the word "foobar bazqux"
 * - whitespace that is not quoted ends a word
 * - the operators ; & && | || < > >> <& >& end a word when they are not
 *   quoted, so "a>b" is the word a, the redirection > and the word b
 * - a word of digits just before < or > is the descriptor of the
 *   redirection: "2>file" is the redirection "2>" and the word file
 * - a newline is the same as ;
 * - # at the start of a word starts a comment, to the end of the line
 */

#include "tokenizer.h"
#include "line.h"

#include <stdbool.h>
#include <string.h>

// the tokens of the line, one after the other (tokens point into this).
// each input byte gives at most one byte of a token, and each token
// needs one end byte, so twice the line length is enough.
static char token_storage[2 * LINE_MAX];

typedef struct
{
    token_list_t *tokens;
    char *next; // the free part of token_storage
} tokenizer_t;

static bool is_operator_char(char c)
{
    return c == ';' || c == '&' || c == '|' || c == '<' || c == '>';
}

static bool ends_word(char c)
{
    return c == '\0' || c == ' ' || c == '\t' || c == '\n' || is_operator_char(c);
}

/**
 * add a token. text is copied into token_storage.
 */
static void add_token(tokenizer_t *t, token_kind_t kind, const char *text, int len)
{
    if (t->tokens->count >= TOKEN_MAX)
    {
        return;
    }
    char *out = t->next;
    memmove(out, text, (size_t)len); // a word is already in place
    out[len] = '\0';
    t->next = out + len + 1;
    t->tokens->kinds[t->tokens->count] = (unsigned char)kind;
    t->tokens->tokens[t->tokens->count++] = out;
}

/**
 * read the double-quoted part at p (after the opening quote) into out.
 * @return where the input continues (after the closing quote).
 */
static const char *double_quoted(const char *p, char *out, int *len)
{
    while (*p && *p != '"')
    {
        if (*p == '\\' && p[1])
        {
            p++;
            // in double quotes a backslash escapes only \, " and $
            if (*p == '$')
            {
                out[(*len)++] = LITERAL_DOLLAR;
                p++;
                continue;
            }
            if (*p != '\\' && *p != '"')
            {
                out[(*len)++] = '\\';
            }
        }
        out[(*len)++] = *p++;
    }
    return *p == '"' ? p + 1 : p;
}

/**
 * read a redirection operator at p, with the descriptor digits before it
 * (none: digits is NULL).
 * @return where the input continues.
 */
static const char *read_redirection(tokenizer_t *t, const char *p, const char *digits,
                                    int digit_count)
{
    char text[16];
    int len = 0;
    for (int i = 0; i < digit_count; i++)
    {
        text[len++] = digits[i];
    }
    text[len++] = *p;
    if (p[1] == *p || p[1] == '&')
    {
        text[len++] = p[1];
        p++;
    }
    else if (*p == '>' && p[1] == '|')
    {
        p++; // >| is > (there is no noclobber option)
    }
    add_token(t, TOK_REDIR, text, len);
    return p + 1;
}

/**
 * read an operator that is not a redirection: ; & && | ||.
 * @return where the input continues.
 */
static const char *read_operator(tokenizer_t *t, const char *p)
{
    if (*p == ';')
    {
        add_token(t, TOK_SEMI, ";", 1);
        return p + 1;
    }
    bool doubled = p[1] == *p;
    if (*p == '&')
    {
        add_token(t, doubled ? TOK_AND : TOK_AMP, doubled ? "&&" : "&", doubled ? 2 : 1);
    }
    else
    {
        add_token(t, doubled ? TOK_OR : TOK_PIPE, doubled ? "||" : "|", doubled ? 2 : 1);
    }
    return p + (doubled ? 2 : 1);
}

/**
 * read a word at p.
 * @return where the input continues.
 */
static const char *read_word(tokenizer_t *t, const char *p)
{
    char *out = t->next;
    int len = 0;
    bool quoted = false;
    bool digits_only = true;
    while (!ends_word(*p))
    {
        if (*p == '\\')
        {
            quoted = true;
            p++;
            if (*p)
            {
                out[len++] = *p == '$' ? LITERAL_DOLLAR : *p;
                p++;
            }
        }
        else if (*p == '\'')
        {
            quoted = true;
            p++;
            while (*p && *p != '\'')
            {
                out[len++] = *p == '$' ? LITERAL_DOLLAR : *p;
                p++;
            }
            if (*p == '\'')
            {
                p++;
            }
        }
        else if (*p == '"')
        {
            quoted = true;
            p = double_quoted(p + 1, out, &len);
        }
        else
        {
            digits_only = digits_only && *p >= '0' && *p <= '9';
            out[len++] = *p++;
        }
    }

    // "2>" and "10<&": the digits are the descriptor of the redirection
    if (!quoted && digits_only && len > 0 && len <= 4 && (*p == '<' || *p == '>'))
    {
        char digits[4];
        memcpy(digits, out, (size_t)len);
        return read_redirection(t, p, digits, len);
    }

    // an empty word that had quotes ('' or "") is a word; one without is
    // not possible here
    if (len > 0 || quoted)
    {
        bool bang = !quoted && len == 1 && out[0] == '!';
        add_token(t, bang ? TOK_BANG : TOK_WORD, out, len);
    }
    return p;
}

void tokenize(char *input, token_list_t *tokens)
{
    tokens->count = 0;
    if (strlen(input) >= LINE_MAX)
    {
        return; // longer than the line editor and -c allow
    }

    tokenizer_t t = {tokens, token_storage};
    const char *p = input;
    while (*p && tokens->count < TOKEN_MAX)
    {
        if (*p == ' ' || *p == '\t')
        {
            p++;
        }
        else if (*p == '\n')
        {
            add_token(&t, TOK_SEMI, ";", 1);
            p++;
        }
        else if (*p == '#')
        {
            while (*p && *p != '\n')
            {
                p++;
            }
        }
        else if (*p == '<' || *p == '>')
        {
            p = read_redirection(&t, p, NULL, 0);
        }
        else if (is_operator_char(*p))
        {
            p = read_operator(&t, p);
        }
        else
        {
            p = read_word(&t, p);
        }
    }
}
