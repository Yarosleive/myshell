#include "../../inc/arithmetic/alexer.h"
#include "../../inc/arithmetic/atoken.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

char *dup_lexeme(char *start, int length) {
    if (length <= 0) {
        return NULL;
    }
    char *copy = malloc(sizeof(char) * (length + 1));
    if (!copy) {
        return NULL;
    }
    memcpy(copy, start, (size_t)length);
    copy[length] = '\0';
    return copy;
}

AToken amake_token(ATokenType type, char *start, int length, int64_t value) {
    AToken token;
    token.type = type;
    token.length = length;
    token.value = value;
    token.data = NULL;

    if (type == ATOKEN_EOF) {
        return token;
    }

    if (length > 0 && start) {
        token.data = dup_lexeme(start, length);
        if (!token.data) {
            token.type = ATOKEN_INVALID;
            token.length = 0;
        }
    }
    return token;
}

void alexer_init(ALexer *lexer, char *input) {
    lexer->input = input;
    if (!input) {
        lexer->input = "";
    }
    lexer->pos = 0;
    lexer->len = (int)strlen(lexer->input);
}

int alexer_at_end(ALexer *lexer) {
    return lexer->pos >= lexer->len;
}

char alexer_peek(ALexer *lexer, int offset) {
    int idx = lexer->pos + offset;
    if (idx < 0 || idx >= lexer->len) {
        return '\0';
    }
    return lexer->input[idx];
}

void alexer_advance(ALexer *lexer, int count) {
    if (count < 0) {
        return;
    }
    lexer->pos += count;
    if (lexer->pos > lexer->len) {
        lexer->pos = lexer->len;
    }
}

int alexer_match(ALexer *lexer, char expected) {
    return !alexer_at_end(lexer) && alexer_peek(lexer, 0) == expected;
}

// читаем слово
AToken alexer_read_identifier(ALexer *lexer) {
    int start = lexer->pos;

    while (!alexer_at_end(lexer)) {
        char c = alexer_peek(lexer, 0);
        if (isalnum(c) || c == '_') {
            alexer_advance(lexer, 1);
        } else {
            break;
        }
    }

    return amake_token(ATOKEN_IDENT, lexer->input + start, lexer->pos - start, 0);
}

// читаем число
AToken alexer_read_number(ALexer *lexer) {
    int start = lexer->pos;

    while (!alexer_at_end(lexer) && isdigit((unsigned char)alexer_peek(lexer, 0))) {
        alexer_advance(lexer, 1);
    }

    // В let дроби не поддерживаются
    if (alexer_match(lexer, '.')) {
        alexer_advance(lexer, 1);
        while (!alexer_at_end(lexer) && isdigit((unsigned char)alexer_peek(lexer, 0))) {
            alexer_advance(lexer, 1);
        }
        return amake_token(ATOKEN_INVALID, lexer->input + start, lexer->pos - start, 0);
    }

    int length = lexer->pos - start;
    char *tmp = malloc(sizeof(char) * (length + 1));
    if (!tmp) {
        return amake_token(ATOKEN_INVALID, lexer->input + start, length, 0);
    }

    memcpy(tmp, lexer->input + start, length);
    tmp[length] = '\0';

    errno = 0;
    char *end = NULL;
    int64_t num = strtoll(tmp, &end, 10);
    int ok = (errno == 0 && end == tmp + length);

    free(tmp);

    if (!ok) {
        return amake_token(ATOKEN_INVALID, lexer->input + start, length, 0);
    }

    return amake_token(ATOKEN_NUMBER, lexer->input + start, length, num);
}

AToken alexer_read_symbol(ALexer *lexer) {
    char *start = lexer->input + lexer->pos;
    char c = alexer_peek(lexer, 0);
    char next = alexer_peek(lexer, 1);

    // Двухсимвольные операторы проверяем до односимвольных
    if (next == '=') {
        switch (c) {
            case '<':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_LESS_EQUAL, start, 2, 0);
            case '>':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_GREATER_EQUAL, start, 2, 0);
            case '=':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_EQUAL_EQUAL, start, 2, 0);
            case '!':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_BANG_EQUAL, start, 2, 0);
            case '+':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_PLUS_EQUAL, start, 2, 0);
            case '-':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_MINUS_EQUAL, start, 2, 0);
            case '*':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_STAR_EQUAL, start, 2, 0);
            case '/':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_SLASH_EQUAL, start, 2, 0);
            case '%':
                alexer_advance(lexer, 2);
                return amake_token(ATOKEN_PERCENT_EQUAL, start, 2, 0);
            default:
                break;
        }
    }

    if (c == '&' && next == '&') {
        alexer_advance(lexer, 2);
        return amake_token(ATOKEN_AND, start, 2, 0);
    }
    if (c == '|' && next == '|') {
        alexer_advance(lexer, 2);
        return amake_token(ATOKEN_OR, start, 2, 0);
    }

    alexer_advance(lexer, 1);
    switch (c) {
        case '(':
            return amake_token(ATOKEN_LPAREN, start, 1, 0);
        case ')':
            return amake_token(ATOKEN_RPAREN, start, 1, 0);
        case '!':
            return amake_token(ATOKEN_BANG, start, 1, 0);
        case '+':
            return amake_token(ATOKEN_PLUS, start, 1, 0);
        case '-':
            return amake_token(ATOKEN_MINUS, start, 1, 0);
        case '*':
            return amake_token(ATOKEN_STAR, start, 1, 0);
        case '/':
            return amake_token(ATOKEN_SLASH, start, 1, 0);
        case '%':
            return amake_token(ATOKEN_PERCENT, start, 1, 0);
        case '<':
            return amake_token(ATOKEN_LESS, start, 1, 0);
        case '>':
            return amake_token(ATOKEN_GREATER, start, 1, 0);
        case '=':
            return amake_token(ATOKEN_EQUAL, start, 1, 0);
        default:
            return amake_token(ATOKEN_INVALID, start, 1, 0);
    }
}

AToken alexer_next_token(ALexer *lexer) {
    // пробелы пропускаем
    while (!alexer_at_end(lexer) && isspace(alexer_peek(lexer, 0))) {
        alexer_advance(lexer, 1);
    }

    if (alexer_at_end(lexer)) {
        return amake_token(ATOKEN_EOF, lexer->input + lexer->len, 0, 0);
    }

    char c = alexer_peek(lexer, 0);
    // читаем слово
    if (isalpha(c) || c == '_') {
        return alexer_read_identifier(lexer);
    }
    // читаем число
    if (isdigit(c)) {
        return alexer_read_number(lexer);
    }
    // читаем оператор
    return alexer_read_symbol(lexer);
}

ATokenlist alexer_tokenize(char *input) {
    ALexer lexer;
    alexer_init(&lexer, input);

    ATokenlist tokens;
    tokens.cap = 16;
    tokens.len = 0;
    tokens.data = malloc(tokens.cap * sizeof(AToken));
    if (!tokens.data) {
        return tokens;
    }

    while (1) {
        AToken token = alexer_next_token(&lexer);
        if (atokenlist_push(&tokens, token) != 0) {
            free(token.data);
            atokenlist_free(&tokens);
            return tokens;
        }
        if (token.type == ATOKEN_EOF) {
            break;
        }
    }

    return tokens;
}

void alexer_free_tokens(ATokenlist *tokens) {
    atokenlist_free(tokens);
}
