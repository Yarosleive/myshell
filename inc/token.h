#pragma once

#include <stdlib.h>
#include <string.h>

typedef enum {
    TOKEN_WORD, // word
    TOKEN_WORD_VAR,

    // Operators
    TOKEN_PIPE, // |
    TOKEN_PIPE_ERR, // |&
    TOKEN_AMPERSAND, // &
    TOKEN_SEMICOLON, // ;
    TOKEN_AND_IF, // &&
    TOKEN_OR_IF, // ||
    TOKEN_LPAREN, // (
    TOKEN_RPAREN, // )
    TOKEN_LESS, // <
    TOKEN_GREATER, // >
    TOKEN_GG, // >>
    TOKEN_AMPERSAND_GREATER, // &>
    TOKEN_AMPERSAND_GG, // &>>
    TOKEN_LESS_GREATER, // <>

    TOKEN_EOF // end of file
} TokenType;

typedef struct {
    TokenType type;
    char *value;
    int length; // длина лексемы
    int has_var;
    int no_split;
} Token;

typedef struct {
    Token *data;
    int len;
    int cap;
} Tokenlist;

void free_token(Token *token);
void free_tokenlist(Tokenlist *list);
char *token_type_name(TokenType type);
