#pragma once

#include "atoken.h"

typedef struct {
    char *input;
    int pos;
    int len;
} ALexer;

void alexer_init(ALexer *lexer, char *input);

AToken alexer_next_token(ALexer *lexer);

ATokenlist alexer_tokenize(char *input);
void alexer_free_tokens(ATokenlist *tokens);

int alexer_at_end(ALexer *lexer);
char alexer_peek(ALexer *lexer, int offset);
void alexer_advance(ALexer *lexer, int count);
int alexer_match(ALexer *lexer, char expected);
AToken alexer_read_identifier(ALexer *lexer);
AToken alexer_read_number(ALexer *lexer);
AToken alexer_read_symbol(ALexer *lexer);
