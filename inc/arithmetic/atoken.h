#pragma once

#include <inttypes.h>

typedef enum {
    ATOKEN_IDENT,
    ATOKEN_NUMBER,

    ATOKEN_LPAREN, // (
    ATOKEN_RPAREN, // )

    // Унарные / логические
    ATOKEN_BANG, // !

    /* Арифметические */
    ATOKEN_PLUS,    // +
    ATOKEN_MINUS,   // -
    ATOKEN_STAR,    // *
    ATOKEN_SLASH,   // /
    ATOKEN_PERCENT, // %

    /* Сравнения */
    ATOKEN_LESS,          // <
    ATOKEN_LESS_EQUAL,    // <=
    ATOKEN_GREATER,       // >
    ATOKEN_GREATER_EQUAL, // >=
    ATOKEN_EQUAL_EQUAL,   // ==
    ATOKEN_BANG_EQUAL,    // !=

    /* Логические */
    ATOKEN_AND, // &&
    ATOKEN_OR,  // ||

    /* Присваивания */
    ATOKEN_EQUAL,         // =
    ATOKEN_PLUS_EQUAL,    // +=
    ATOKEN_MINUS_EQUAL,   // -=
    ATOKEN_STAR_EQUAL,    // *=
    ATOKEN_SLASH_EQUAL,   // /=
    ATOKEN_PERCENT_EQUAL, // %=

    /* Служебные */
    ATOKEN_EOF,
    ATOKEN_INVALID
} ATokenType;

typedef struct {
    ATokenType type;
    char *data;
    int length;    // длина лексемы (удобно для поиска в таблице переменных)
    int64_t value; // значение для TOKEN_NUMBER
} AToken;

typedef struct {
    AToken *data;
    int len;
    int cap;
} ATokenlist;

int atokenlist_push(ATokenlist *list, AToken token);
void atokenlist_free(ATokenlist *list);