#include "token.h"
#include "lexer.h"
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

int is_operator_char(char c) {
    return c == '|' || c == '&' || c == ';' || c == '>' || c == '<' || c == '(' || c == ')';
}

int is_word_start(char c) {
    return c != '\0' && !isspace(c) && !is_operator_char(c);
}

Lexer make_lexer(const char *input) {
    Lexer lexer;
    lexer.pos = 0;
    lexer.len = (int)strlen(input);
    lexer.input = input;
    lexer.has_error = 0;
    return lexer;
}

// основная функция
Tokenlist tokenize(Lexer *lexer) {
    Tokenlist tokens;
    init_tokenlist(&tokens, 4);
    if (tokens.data == NULL) {
        perror("Lexer: malloc failed");
        exit(1);
    }

    while (1) {
        if (lexer->has_error) {
            break;
        }
        Token token = next_token(lexer);
        if (lexer->has_error) {
            free_token(&token);
            break;
        }
        if (tokenlist_push(&tokens, token) != 0) {
            free_token(&token);
            perror("Lexer: realloc failed");
            lexer->has_error = 1;
            break;
        }
        if (token.type == TOKEN_EOF) {
            break;
        }
    }

    if (lexer->has_error) {
        free_tokenlist(&tokens);
    }
    return tokens;
}

// определяем, каким будет следующий токен
Token next_token(Lexer *lexer) {
    while (!at_end(lexer)) {
        char c = peek(lexer, 0);
        if (c == '\n') {
            advance(lexer, 1);
            return make_token(TOKEN_NEWLINE, NULL, 0);
        }
        if (c == '#') { // комменты скипаем
            while (!at_end(lexer) && peek(lexer, 0) != '\n') {
                advance(lexer, 1);
            }
        } else if (isspace((unsigned char)c)) { // пробелы - скип
            advance(lexer, 1);
        } else {
            break;
        }
    }

    Token token = make_token(TOKEN_EOF, NULL, 0);

    if (lexer->has_error) {
        return token;
    }

    if (at_end(lexer) || peek(lexer, 0) == '#') {
        return token;
    }

    if (is_word_start(peek(lexer, 0))) {
        return read_word(lexer);
    }

    return read_operator(lexer);
}

// читаем сегмент-цитату и в out_mode передаем тип сегмента
char *read_quote(Lexer *lexer, SegmentMode *out_mode) {
    char quote = peek(lexer, 0);
    *out_mode = (quote == '\'') ? SEG_SINGLE : SEG_DOUBLE;
    advance(lexer, 1);

    int start = lexer->pos;
    // дохлжим до конца цитаты
    while (!at_end(lexer) && peek(lexer, 0) != quote) {
        if (quote == '"' && peek(lexer, 0) == '\\') {
            char next = peek(lexer, 1);
            // экранируем сиволы внутри двойных кавычек
            if (next == '\\' || next == '"' || next == '$') {
                advance(lexer, 1);
            }
        }
        advance(lexer, 1);
    }

    if (at_end(lexer)) {
        lexer_error(lexer, "unclosed quote");
        return NULL;
    }

    int end = lexer->pos;
    advance(lexer, 1); // закрывающая кавычка

    int max_len = end - start;
    char *word = malloc(max_len + 1);
    if (word == NULL) {
        perror("Lexer: malloc failed");
        exit(1);
    }

    // прохожимся во второй раз и добавляем слово в сегмент
    int j = 0;
    for (int i = start; i < end; ++i) {
        // экранирование
        if (quote == '"' && lexer->input[i] == '\\') {
            char next = lexer->input[i + 1];
            if (next == '\\') { // добавляем '/' в строке
                word[j++] = '\\';
                word[j++] = '\\';
                ++i;
                continue;
            }
            if (next == '"') {
                word[j++] = next; // добавляем кавычку в строку
                ++i;
                continue;
            }
        }
        word[j++] = lexer->input[i];
    }
    word[j] = '\0';
    return word;
}

// сброс накопленного plain в SEG_NONE
int flush_plain(Token *token, char **plain, int *plain_len) {
    if (*plain_len == 0) {
        return 0;
    }
    int rc = token_add_segment(token, *plain, *plain_len, SEG_NONE);
    *plain_len = 0;
    return rc;
}

// ИЗМЕНЕНО: вместо склейки в одну строку собираем TokenSegment[]
Token read_word(Lexer *lexer) {
    Token token = make_token(TOKEN_WORD, NULL, 0);

    int plain_cap = 32;
    int plain_len = 0;
    char *plain = malloc(sizeof(char) * plain_cap);
    if (plain == NULL) {
        perror("Lexer: malloc failed");
        exit(1);
    }

    while (!at_end(lexer)) {
        char c = peek(lexer, 0);
        if (isspace((unsigned char)c) || is_operator_char(c)) {
            break;
        }

        if (c == '\'' || c == '"') {
            // сбрасываем уже порчитанное перед чтением цитаты
            // так как может быть abc'...'
            if (flush_plain(&token, &plain, &plain_len) != 0) {
                perror("Lexer: realloc failed");
                lexer->has_error = 1;
            }

            // читаем выражение в кавычках
            SegmentMode mode = SEG_NONE;
            char *part = read_quote(lexer, &mode);
            if (lexer->has_error) {
                free(part);
                free(plain);
                free_token(&token);
                return make_token(TOKEN_EOF, NULL, 0);
            }

            int rc = token_add_segment(&token, part ? part : "", part ? strlen(part) : 0, mode);
            free(part);
            if (rc != 0) {
                perror("Lexer: realloc failed");
                lexer->has_error = 1;
            }
            continue;
        } else if (c == '\\') { // экранирование
            advance(lexer, 1);

            if (at_end(lexer)) {
                c = '\\';
            } else if (peek(lexer, 0) == '\n') {
                advance(lexer, 1);
                continue;
            } else {
                c = peek(lexer, 0);
                advance(lexer, 1);
                // экранирование зарезервированных слов
                if (isspace(c) || c == '{' || c == '}' || c == '!') {
                    // добавляем слово-сегмент до экранирования и сегмент экранированное слово
                    if (flush_plain(&token, &plain, &plain_len) != 0 ||
                        token_add_segment(&token, &c, 1, SEG_SINGLE) != 0) {
                        free(plain);
                        free_token(&token);
                        lexer->has_error = 1;
                        return make_token(TOKEN_EOF, NULL, 0);
                    }
                    continue;
                }
                if (c == '$' || c == '\\') { // добавляем '\' и не делаем континью
                    if (plain_len + 3 > plain_cap) {
                        int new_cap = plain_cap * 2;
                        char *new_plain = realloc(plain, new_cap);
                        if (new_plain == NULL) {
                            free(plain);
                            free_token(&token);
                            lexer->has_error = 1;
                            return make_token(TOKEN_EOF, NULL, 0);
                        }
                        plain = new_plain;
                        plain_cap = new_cap;
                    }
                    plain[plain_len++] = '\\';
                }
            }
        } else {
            advance(lexer, 1);
        }

        if (plain_len + 2 > plain_cap) {
            int new_cap = plain_cap * 2;
            char *new_plain = realloc(plain, new_cap);
            if (new_plain == NULL) {
                perror("Lexer: realloc failed");
                lexer->has_error = 1;
            }
            plain = new_plain;
            plain_cap = new_cap;
        }
        plain[plain_len++] = c;
    }

    // сбрасываем оставшийся сегмент
    if (flush_plain(&token, &plain, &plain_len) != 0) {
        perror("Lexer: realloc failed");
        lexer->has_error = 1;
    }

    free(plain);
    token_get_value(&token); // кэш для отладки/вывода
    return token;
}

// сегмент SEG_NONE для оператора
Token read_operator(Lexer *lexer) {
    TokenType type;
    int len = 1;

    switch (peek(lexer, 0)) {
        case '|':
            if (peek(lexer, 1) == '&') {
                type = TOKEN_PIPE_ERR;
                len = 2;
            } else if (peek(lexer, 1) == '|') {
                type = TOKEN_OR_IF;
                len = 2;
            } else {
                type = TOKEN_PIPE;
            }
            break;

        case '&':
            if (peek(lexer, 1) == '>') {
                if (peek(lexer, 2) == '>') {
                    type = TOKEN_AMPERSAND_GG;
                    len = 3;
                } else {
                    type = TOKEN_AMPERSAND_GREATER;
                    len = 2;
                }
            } else if (peek(lexer, 1) == '&') {
                type = TOKEN_AND_IF;
                len = 2;
            } else {
                type = TOKEN_AMPERSAND;
            }
            break;

        case '>':
            if (peek(lexer, 1) == '>') {
                type = TOKEN_GG;
                len = 2;
            } else {
                type = TOKEN_GREATER;
            }
            break;

        case '<':
            if (peek(lexer, 1) == '>') {
                type = TOKEN_LESS_GREATER;
                len = 2;
            } else {
                type = TOKEN_LESS;
            }
            break;

        case ';':
            type = TOKEN_SEMICOLON;
            break;

        case '(':
            type = TOKEN_LPAREN;
            break;

        case ')':
            type = TOKEN_RPAREN;
            break;

        default:
            lexer_error(lexer, "unknown operator");
            return make_token(TOKEN_EOF, NULL, 0);
    }

    char *text = strndup(lexer->input + lexer->pos, len);
    if (text == NULL) {
        perror("Lexer: strdup failed");
        lexer->has_error = 1;
        return make_token(TOKEN_EOF, NULL, 0);
    }
    advance(lexer, len);

    Token token = make_token(type, text, len);
    if (token_add_segment(&token, text, len, SEG_NONE) != 0) {
        free_token(&token);
        lexer->has_error = 1;
        return make_token(TOKEN_EOF, NULL, 0);
    }
    return token;
}

char peek(Lexer *lexer, int offset) {
    int index = lexer->pos + offset;
    if (index >= lexer->len) {
        return '\0';
    }
    return lexer->input[index];
}

void advance(Lexer *lexer, int count) {
    lexer->pos += count;
}

int match(Lexer *lexer, char expected) {
    return !at_end(lexer) && peek(lexer, 0) == expected;
}

int at_end(Lexer *lexer) {
    return lexer->pos >= lexer->len;
}

void lexer_error(Lexer *lexer, const char *msg) {
    if (!lexer->has_error) {
        fprintf(stderr, "my_shell: syntax error: %s\n", msg);
        lexer->has_error = 1;
    }
}

// ыводим и склеенное значение, и сегменты с их режимами
void print_tokens(const Tokenlist *tokens) {
    for (int i = 0; i < tokens->len; i++) {
        const Token *token = &tokens->data[i];

        printf("[%d] %-12s value='%s' length=%d segs=%d\n", i, token_type_name(token->type),
               token->value ? token->value : "", token->length, token->seg_len);
        for (int s = 0; s < token->seg_len; ++s) {
            const char *mode_name = token->segs[s].mode == SEG_SINGLE   ? "SINGLE"
                                    : token->segs[s].mode == SEG_DOUBLE ? "DOUBLE"
                                                                        : "NONE";
            printf("     seg[%d] %-6s '%s'\n", s, mode_name, token->segs[s].text);
        }
    }
}
