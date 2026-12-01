/**
 * @file sh.h
 * @brief The token list that the shell's parts share.
 */

#pragma once

#define TOKEN_MAX 256 // tokens in one command line

// the tokenizer writes a quoted $ ('$', \$) as this byte, so expansion
// leaves it alone and then writes it back as $
#define LITERAL_DOLLAR '\x1f'

/**
 * the kind of a token. an operator is an operator only when it is not
 * quoted: a quoted "|" is a word.
 */
typedef enum
{
    TOK_WORD,  // a word (quotes and escapes removed)
    TOK_BANG,  // "!" before a pipeline: invert its exit status
    TOK_PIPE,  // |
    TOK_AND,   // &&
    TOK_OR,    // ||
    TOK_AMP,   // & (run the list before it in the background)
    TOK_SEMI,  // ; or a newline
    TOK_REDIR, // a redirection: [n]<, [n]>, [n]>>, [n]<&, [n]>&
} token_kind_t;

typedef struct
{
    int count;
    char *tokens[TOKEN_MAX];
    unsigned char kinds[TOKEN_MAX]; // a token_kind_t for each token
} token_list_t;
