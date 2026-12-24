#include "token.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Token make_token(TokenType type, char *value, int length) {
    Token token;
    token.type = type;
    token.value = value;
    token.length = length;
    token.segs = NULL;
    token.seg_len = 0;
    token.seg_cap = 0;
    return token;
}

// добавляем сегмент в конец токена
int token_add_segment(Token *token, const char *text, int length, SegmentMode mode) {
    if (!token) {
        return -1;
    }

    // увеличиваем макс кол-во сегментов
    if (token->seg_len >= token->seg_cap) {
        int new_cap = token->seg_cap == 0 ? 4 : token->seg_cap * 2;
        TokenSegment *new_segs = realloc(token->segs, sizeof(TokenSegment) * new_cap);
        if (!new_segs) {
            return -1;
        }
        token->segs = new_segs;
        token->seg_cap = new_cap;
    }

    char *copy = malloc(length + 1);
    if (!copy) {
        return -1;
    }
    if (length > 0 && text) {
        memcpy(copy, text, length);
    }
    copy[length] = '\0';

    token->segs[token->seg_len].text = copy;
    token->segs[token->seg_len].length = length;
    token->segs[token->seg_len].mode = mode;
    token->seg_len++;
    return 0;
}

// собирает value из segs
void token_get_value(Token *token) {
    if (!token) {
        return;
    }

    free(token->value);
    token->value = NULL;
    token->length = 0;

    if (token->seg_len == 0) {
        return;
    }

    // собираем длину
    int total = 0;
    for (int i = 0; i < token->seg_len; ++i) {
        total += token->segs[i].length;
    }

    char *buf = malloc(total + 1);
    if (!buf) {
        return;
    }

    int pos = 0;
    for (int i = 0; i < token->seg_len; ++i) {
        if (token->segs[i].length > 0 && token->segs[i].text) {
            // копируем текст сегмента
            memcpy(buf + pos, token->segs[i].text, token->segs[i].length);
            pos += token->segs[i].length;
        }
    }
    buf[pos] = '\0';

    token->value = buf;
    token->length = pos;
}

// создаем массив токенов
void init_tokenlist(Tokenlist *list, int cap) {
    if (!list) {
        return;
    }
    if (cap <= 0) {
        cap = 4;
    }
    list->data = malloc(sizeof(Token) * cap);
    list->len = 0;
    list->cap = list->data ? cap : 0;
}

// добавление в массив токенов
int tokenlist_push(Tokenlist *list, Token token) {
    if (!list) {
        return -1;
    }
    if (list->len >= list->cap) {
        int new_cap = list->cap == 0 ? 4 : list->cap * 2;
        Token *new_data = realloc(list->data, sizeof(Token) * new_cap);
        if (!new_data) {
            return -1;
        }
        list->data = new_data;
        list->cap = new_cap;
    }
    list->data[list->len++] = token;
    return 0;
}

// освобождение токена
void free_token(Token *token) {
    if (!token) {
        return;
    }

    // освобождаем сегменты
    if (token->segs) {
        for (int i = 0; i < token->seg_len; ++i) {
            free(token->segs[i].text);
            token->segs[i].text = NULL;
            token->segs[i].length = 0;
        }
        free(token->segs);
        token->segs = NULL;
    }
    token->seg_len = 0;
    token->seg_cap = 0;

    free(token->value);
    token->value = NULL;
    token->length = 0;
}

// освобождаем массив токенов
void free_tokenlist(Tokenlist *list) {
    if (!list) {
        return;
    }
    for (int i = 0; i < list->len; ++i) {
        free_token(&list->data[i]);
    }
    free(list->data);
    list->data = NULL;
    list->len = 0;
    list->cap = 0;
}

const char *token_type_name(TokenType type) {
    switch (type) {
        case TOKEN_WORD:
            return "word";
        case TOKEN_NEWLINE:
            return "newline";
        case TOKEN_PIPE:
            return "| - token pipe";
        case TOKEN_PIPE_ERR:
            return "|& - token pipe with stderr";
        case TOKEN_AMPERSAND:
            return "& - token ampersand";
        case TOKEN_SEMICOLON:
            return "; - token semicolon";
        case TOKEN_AND_IF:
            return "&& - token and if";
        case TOKEN_OR_IF:
            return "|| - token or if";
        case TOKEN_LPAREN:
            return "( - token lparen";
        case TOKEN_RPAREN:
            return ") - token rparen";
        case TOKEN_LESS:
            return "< - token less";
        case TOKEN_GREATER:
            return "> - token greater";
        case TOKEN_GG:
            return ">> - token gg";
        case TOKEN_AMPERSAND_GREATER:
            return "&> - token ampersand greater";
        case TOKEN_LESS_GREATER:
            return "<> - token less greater";
        case TOKEN_AMPERSAND_GG:
            return "&>> - token ampersand gg";
        case TOKEN_EOF:
            return "eof token";
        default:
            return "unknown token";
    }
}
