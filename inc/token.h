#pragma once

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    TOKEN_WORD,     // word (состоит из 1 или более сегментов)

    // Operators
    TOKEN_PIPE,              // |
    TOKEN_PIPE_ERR,          // |&
    TOKEN_AMPERSAND,         // &
    TOKEN_SEMICOLON,         // ;
    TOKEN_AND_IF,            // &&
    TOKEN_OR_IF,             // ||
    TOKEN_LPAREN,            // (
    TOKEN_RPAREN,            // )
    TOKEN_LESS,              // <
    TOKEN_GREATER,           // >
    TOKEN_GG,                // >>
    TOKEN_AMPERSAND_GREATER, // &>
    TOKEN_AMPERSAND_GG,      // &>>
    TOKEN_LESS_GREATER,      // <>

    TOKEN_NEWLINE,           // перевод строки
    TOKEN_EOF // end of file
} TokenType;

typedef enum {
    SEG_NONE = 0, // без кавычек: $VAR раскрывается, слова разделяются пробелом
    SEG_SINGLE,   // '...': литерал, $ не раскрывается
    SEG_DOUBLE    // "...": $VAR раскрывается, без разделения слов
} SegmentMode;

// сегмент слова
typedef struct TokenSegment {
    char *text;
    int length;
    SegmentMode mode;
} TokenSegment;

typedef struct {
    TokenType type;
    char *value;         // склеенная строка для отладки/вывода (или NULL)
    int length;          // длина value или 0
    TokenSegment *segs;  // массив сегментов слова
    int seg_len;
    int seg_cap;
} Token;

typedef struct {
    Token *data;
    int len;
    int cap;
} Tokenlist;

Token make_token(TokenType type, char *value, int length);
int token_add_segment(Token *token, const char *text, int length, SegmentMode mode);
void token_get_value(Token *token);

void init_tokenlist(Tokenlist *list, int initial_cap);
int tokenlist_push(Tokenlist *list, Token token);
void free_token(Token *token);
void free_tokenlist(Tokenlist *list);
const char *token_type_name(TokenType type);
