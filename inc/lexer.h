#pragma once

#include "token.h"

typedef struct {
    const char *input;
    int pos;
    int len;
    int has_error;
} Lexer;

void lexer_error(Lexer *lexer, const char *msg);
Tokenlist tokenize(Lexer *lexer);
Lexer make_lexer(const char *input);

Token next_token(Lexer *lexer);
char *read_quote(Lexer *lexer, SegmentMode *out_mode);
Token read_word(Lexer *lexer);
Token read_operator(Lexer *lexer);

char peek(Lexer *lexer, int offset);
void advance(Lexer *lexer, int count);
int match(Lexer *lexer, char expected);
int at_end(Lexer *lexer);

void print_tokens(const Tokenlist *tokens);
