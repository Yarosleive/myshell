#include "parser.h"
#include "token.h"
#include "ast.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/*Идея такая: существуют разные "уровни" строки интерпретатора
Под каждый уровень написана своя фунция
Формируем дерево по этим уровням*/

// клонировании Token -> WordExpr
int clone_token_to_word_expr(const Token *token, WordExpr *out) {
    memset(out, 0, sizeof(*out));
    
    if (!token) {
        return 0;
    }

    if (token->segs && token->seg_len > 0) {
        int seg_len = token->seg_len;
        TokenSegment *segs = calloc(seg_len, sizeof(TokenSegment));

        if (!segs) {
            return -1;
        }

        for (int i = 0; i < seg_len; ++i) {
            int len = token->segs[i].length;
            char *txt = malloc(sizeof(char) * (len + 1));
            if (!txt) {
                for (int j = 0; j < i; ++j) {
                    free(segs[j].text);
                }
                free(segs);
                return -1;
            }
            if (len > 0 && token->segs[i].text) {
                // копируем текст сегмента
                memcpy(txt, token->segs[i].text, len);
            }
            txt[len] = '\0';
            segs[i].text = txt;
            segs[i].length = token->segs[i].length; // копируем длину
            segs[i].mode = token->segs[i].mode; // копируем мод
        }

        out->segs = segs;
        out->seg_len = token->seg_len;
    } else { // сегментов нет ""
        char *src = token->value ? token->value : "";
        int len = token->length > 0 ? token->length : strlen(src);
        TokenSegment *segs = malloc(sizeof(TokenSegment));
        char *txt = malloc((size_t)len + 1);
        if (!segs || !txt) {
            free(segs);
            free(txt);
            return -1;
        }
        if (len > 0) {
            memcpy(txt, src, len);
        }
        txt[len] = '\0';
        segs[0].text = txt;
        segs[0].length = len;
        segs[0].mode = SEG_NONE;
        out->segs = segs;
        out->seg_len = 1;
    }

    if (token->value) {
        out->value = strdup(token->value);
        if (!out->value) {
            free_word_expr(out);
            return -1;
        }
    }
    return 0;
}


void free_word_expr_array(WordExpr *args, int count) {
    if (!args) {
        return;
    }
    for (int i = 0; i < count; ++i) {
        free_word_expr(&args[i]);
    }
    free(args);
}

// является ли слова зарезервированным
int is_reserved_word(Token token, char *word) {
    if (token.type != TOKEN_WORD || token.seg_len != 1) {
        return 0;
    }

    if (token.segs[0].mode != SEG_NONE) {
        return 0;
    }
    return strcmp(token.segs[0].text, word) == 0;
}

// Аналок конструктора
Parser make_parser(Tokenlist *tokens) {
    Parser parser;
    parser.tokens = tokens;
    parser.pos = 0;
    parser.has_error = 0;
    return parser;
}

// создать узел дерева
ExprNode *make_binary(NodeType type, ExprNode *left, ExprNode *right, OpType op) {
    ExprNode *expr = malloc(sizeof(ExprNode));
    if (expr == NULL) {
        perror("Parser: malloc failed for binary");
        exit(1);
    }

    expr->type = type;
    expr->binary.left = left;
    expr->binary.right = right;
    expr->binary.op = op;
    return expr;
}

ExprNode *make_simple(NodeType type, ExprNode *redirs, WordExpr *args, int argc) {
    ExprNode *expr = calloc(1, sizeof(ExprNode));
    if (expr == NULL) {
        perror("Parser: malloc failed for simple");
        exit(1);
    }

    expr->type = type;
    expr->simple.redirs = redirs;
    expr->simple.argc = argc;
    int alloc_argc = argc > 0 ? argc : 1;
    expr->simple.args = calloc((size_t)alloc_argc, sizeof(WordExpr));
    if (expr->simple.args == NULL) {
        perror("Parser: malloc failed for simple args");
        exit(1);
    }

    for (int i = 0; i < argc; ++i) {
        expr->simple.args[i] = args[i];
    }
    return expr;
}

// клонирует сегменты имени файла из Token в WordExpr
ExprNode *make_redir(NodeType type, ExprNode *next, Token *fname, RedirOp op) {
    ExprNode *expr = calloc(1, sizeof(ExprNode));
    if (expr == NULL) {
        perror("Parser: malloc failed for redir");
        exit(1);
    }

    expr->type = type;
    expr->redir.next = next;
    expr->redir.op = op;
    if (clone_token_to_word_expr(fname, &expr->redir.fname) != 0) {
        perror("Parser: clone failed for redir fname");
        exit(1);
    }
    return expr;
}

// узел типа group
static ExprNode *make_group(ExprNode *inner, ExprNode *redirs) {
    ExprNode *expr = malloc(sizeof(ExprNode));
    if (expr == NULL) {
        perror("Parser: malloc failed for group");
        exit(1);
    }
    expr->type = NODE_GROUP;
    expr->group.inner = inner;
    expr->group.redirs = redirs;
    return expr;
}

// узел для сабшелл
ExprNode *make_subshell(NodeType type, ExprNode *inner, ExprNode *redirs) {
    ExprNode *expr = malloc(sizeof(ExprNode));
    if (expr == NULL) {
        perror("Parser: malloc failed for subshell");
        exit(1);
    }

    expr->type = type;
    expr->subshell.inner = inner;
    expr->subshell.redirs = redirs;
    return expr;
}

// узел для отрицания
ExprNode *make_not_expr(NodeType type, ExprNode *inner) {
    ExprNode *expr = malloc(sizeof(ExprNode));
    if (expr == NULL) {
        perror("Parser: malloc failed for subshell");
        exit(1);
    }

    expr->type = type;
    expr->not_expr.inner = inner;
    return expr;
}

// узел для time
ExprNode *make_time_expr(NodeType type, ExprNode *inner) {
    ExprNode *expr = malloc(sizeof(ExprNode));
    if (expr == NULL) {
        perror("Parser: malloc failed for subshell");
        exit(1);
    }

    expr->type = type;
    expr->time_expr.inner = inner;
    return expr;
}

// создаем слово с узлами
ExprNode *make_word(NodeType type, const Token *token) {
    ExprNode *expr = calloc(1, sizeof(ExprNode));
    if (expr == NULL) {
        perror("Parser: malloc failed for word");
        exit(1);
    }

    expr->type = type;
    if (clone_token_to_word_expr(token, &expr->word.word) != 0) {
        perror("Parser: clone failed for word");
        exit(1);
    }
    return expr;
}

// определяем тип операции
OpType define_op_type(Token token) {
    switch (token.type) {
        case TOKEN_OR_IF:
            return OP_OR_IF;
        case TOKEN_AND_IF:
            return OP_AND_IF;
        case TOKEN_SEMICOLON:
            return OP_SEMICOLON;
        case TOKEN_PIPE:
            return OP_PIPE;
        case TOKEN_PIPE_ERR:
            return OP_PIPE_ERR;
        case TOKEN_AMPERSAND:
            return OP_AMPERSAND;
        default:
            fprintf(stderr, "Parser: Unknown op\n");
            exit(1);
    }
}

// тип перенаправления
RedirOp define_redir_op(Token token) {
    switch (token.type) {
        case TOKEN_LESS:
            return REDIR_LESS;
        case TOKEN_GREATER:
            return REDIR_GREATER;
        case TOKEN_GG:
            return REDIR_GG;
        case TOKEN_AMPERSAND_GREATER:
            return REDIR_AMPERSAND_GREATER;
        case TOKEN_LESS_GREATER:
            return REDIR_LESS_GREATER;
        case TOKEN_AMPERSAND_GG:
            return REDIR_AMPERSAND_GG;
        default:
            return REDIR_INVALID;
    }
}

// основная функция
ExprNode *parse(Parser *parser) {
    while (p_match(parser, TOKEN_NEWLINE)) {
        continue;
    }
    if (p_check(parser, TOKEN_EOF)) {
        return NULL;
    }
    ExprNode *root = parse_list(parser, 0);
    if (parser->has_error) {
        free_ast(root);
        return NULL;
    }
    p_expect(parser, TOKEN_EOF);
    if (parser->has_error) {
        free_ast(root);
        return NULL;
    }
    return root;
}

/* list        = and_or , { ( ";" | "&" ) , [ and_or ] } ; */
ExprNode *parse_list(Parser *parser, int in_group) { // in_group - в группе ли
    while (p_match(parser, TOKEN_NEWLINE)) {
        continue;
    }

    ExprNode *left = parse_and_or(parser);

    if (parser->has_error) {
        free_ast(left);
        return NULL;
    }

    while (p_match(parser, TOKEN_SEMICOLON) || p_match(parser, TOKEN_AMPERSAND) ||
            p_match(parser, TOKEN_NEWLINE)) {
        TokenType separator = p_previous(parser).type;
        OpType op = separator == TOKEN_AMPERSAND ? OP_AMPERSAND : OP_SEMICOLON;
        int has_newline = separator == TOKEN_NEWLINE;

        while (p_match(parser, TOKEN_NEWLINE)) {
            has_newline = 1;
        }

        ExprNode *right = NULL;
        // если были внутри группы - ждём }
        int group_end = in_group && is_reserved_word(p_peek(parser, 0), "}") &&
                        (separator == TOKEN_SEMICOLON || has_newline);
        
        if (!p_check(parser, TOKEN_EOF) && !p_check(parser, TOKEN_RPAREN) && !group_end) {
            right = parse_and_or(parser);
            if (parser->has_error) {
                free_ast(right);
                free_ast(left);
                return NULL;
            }
        }

        left = make_binary(NODE_LIST, left, right, op);
        if (group_end) {
            break;
        }
    }
    return left;
}

// and_or      = pipeline , { ( "&&" | "||" ) , pipeline } ;
ExprNode *parse_and_or(Parser *parser) {
    ExprNode *left = parse_pipeline(parser);
    if (parser->has_error) {
        free_ast(left);
        return NULL;
    }
    while (p_match(parser, TOKEN_AND_IF) || p_match(parser, TOKEN_OR_IF)) {
        OpType op = define_op_type(p_previous(parser));
        while (p_match(parser, TOKEN_NEWLINE)) {
            continue;
        }
        ExprNode *right = parse_pipeline(parser);
        if (right == NULL || parser->has_error) {
            parser->has_error = 1;
            parser_error(parser, "expected pipeline after logical operator");
            free_ast(left);
            free_ast(right);
            return NULL;
        }
        left = make_binary(NODE_AND_OR, left, right, op);
    }
    return left;
}

// "!"? pipeline    = command , { "|" , command } ;
ExprNode *parse_pipeline(Parser *parser) {
    int timed = 0;
    int negated = 0;
    // есть ли time
    if (!parser->has_error && is_reserved_word(p_peek(parser, 0), "time")) {
        timed = 1;
        p_advance(parser); // съедаем зарезервированное '!'
    }
    // есть ли отрицание
    if (!parser->has_error && is_reserved_word(p_peek(parser, 0), "!")) {
        negated = 1;
        p_advance(parser); // съедаем зарезервированное '!'
    }

    ExprNode *left = parse_command(parser);
    if (parser->has_error) {
        free_ast(left);
        return NULL;
    }
    while (p_match(parser, TOKEN_PIPE) || p_match(parser, TOKEN_PIPE_ERR)) {
        OpType op = define_op_type(p_previous(parser));
        while (p_match(parser, TOKEN_NEWLINE)) {
            continue;
        }
        ExprNode *right = parse_command(parser);
        if (right == NULL || parser->has_error) {
            parser->has_error = 1;
            parser_error(parser, "expected command after pipe");
            free_ast(left);
            free_ast(right);
            return NULL;
        }
        left = make_binary(NODE_PIPELINE, left, right, op);
    }

    if (negated) {
        left = make_not_expr(NODE_NOT, left);
    }

    if (timed) {
        left = make_time_expr(NODE_TIME, left);
    }

    return left;
}

// command = simple | subshell | group
ExprNode *parse_command(Parser *parser) {
    if (parser->has_error) {
        return NULL;
    }
    if (p_match(parser, TOKEN_LPAREN)) {
        return parse_subshell(parser);
    }
    
    // группа ли
    if (is_reserved_word(p_peek(parser, 0), "{")) {
        p_advance(parser);
        return parse_group(parser);
    }

    if (is_reserved_word(p_peek(parser, 0), "}")) {
        parser_error(parser, "unexpected '}'");
        return NULL;
    }
    return parse_simple(parser);
}

// subshell    = "(" , list , ")" , { redirection } ;
ExprNode *parse_subshell(Parser *parser) {
    ExprNode *list = parse_list(parser, 0);
    if (parser->has_error) {
        free_ast(list);
        return NULL;
    }

    if (!p_match(parser, TOKEN_RPAREN)) {
        parser_error(parser, "expected ')' after subshell");
        free_ast(list);
        return NULL;
    }

    ExprNode *redirs = parse_redirection(parser);
    if (parser->has_error) {
        free_ast(list);
        free_ast(redirs);
        return NULL;
    }

    return make_subshell(NODE_SUBSHELL, list, redirs);
}

// group = "{" linebreak list "}" redirection*
ExprNode *parse_group(Parser *parser) {
    ExprNode *list = parse_list(parser, 1);
    if (parser->has_error) {
        free_ast(list);
        return NULL;
    }

    if (!is_reserved_word(p_peek(parser, 0), "}")) {
        parser_error(parser, "expected '}' after group");
        free_ast(list);
        return NULL;
    }

    p_advance(parser);

    ExprNode *redirs = parse_redirection(parser);
    if (parser->has_error) {
        free_ast(list);
        free_ast(redirs);
        return NULL;
    }

    return make_group(list, redirs);
}

int is_redir_token(Parser *parser) {
    return p_check(parser, TOKEN_LESS) || p_check(parser, TOKEN_GREATER) ||
           p_check(parser, TOKEN_GG) || p_check(parser, TOKEN_LESS_GREATER) ||
           p_check(parser, TOKEN_AMPERSAND_GREATER) || p_check(parser, TOKEN_AMPERSAND_GG);
}

// redirection = ( "<" | ">" | ">>" | "&>" | "&<" | "<>") , word ;
ExprNode *parse_redirection(Parser *parser) {
    if (parser->has_error) {
        return NULL;
    }
    if (is_redir_token(parser)) {
        Token *operator = p_advance(parser);
        RedirOp op = define_redir_op(*operator);
        if (op == REDIR_INVALID) {
            parser_error(parser, "unknown redirection");
            return NULL;
        }
        if (!p_check(parser, TOKEN_WORD)) {
            parser_error(parser, "expected filename after redirection");
            return NULL;
        }
        Token *fname = p_advance(parser);
        ExprNode *next = parse_redirection(parser);
        if (parser->has_error) {
            free_ast(next);
            return NULL;
        }
        return make_redir(NODE_REDIR, next, fname, op);
    }
    return NULL;
}

// simple      = { redirection } , word , { word | redirection } ;
ExprNode *parse_simple(Parser *parser) {
    ExprNode *first_redir = parse_redirection(parser);
    if (parser->has_error) {
        free_ast(first_redir);
        return NULL;
    }

    if (!p_check(parser, TOKEN_WORD)) {
        parser_error(parser, "expected command name");
        free_ast(first_redir);
        return NULL;
    }
    Token *command = p_advance(parser);

    ExprNode *last_redir = first_redir;
    
    while (last_redir != NULL && last_redir->redir.next != NULL) {
        last_redir = last_redir->redir.next;
    }

    int cap = 4;
    int len = 0;
    WordExpr *args = calloc(cap, sizeof(WordExpr));
    if (args == NULL) {
        perror("malloc failed");
        exit(1);
    }

    // копируем сегменты токена в узел
    if (clone_token_to_word_expr(command, &args[0]) != 0) {
        free_word_expr_array(args, 0);
        free_ast(first_redir);
        parser->has_error = 1;
        return NULL;
    }
    len = 1;

    while (p_check(parser, TOKEN_WORD) || is_redir_token(parser)) {
        if (is_redir_token(parser)) {
            ExprNode *redir = parse_redirection(parser);
            if (parser->has_error) {
                free_word_expr_array(args, len);
                free_ast(first_redir);
                return NULL;
            }
            if (last_redir == NULL) {
                first_redir = redir;
            } else {
                last_redir->redir.next = redir;
            }
            last_redir = redir;
            while (last_redir->redir.next != NULL) {
                last_redir = last_redir->redir.next;
            }
        } else {
            if (len >= cap) {
                int new_cap = cap * 2;
                WordExpr *tmp = realloc(args, sizeof(WordExpr) * new_cap);
                if (tmp == NULL) {
                    perror("realloc failed");
                    free_word_expr_array(args, len);
                    free_ast(first_redir);
                    parser->has_error = 1;
                    return NULL;
                }
                args = tmp;
                cap = new_cap;
            }
            Token *token = p_advance(parser);
            if (clone_token_to_word_expr(token, &args[len]) != 0) {
                free_word_expr_array(args, len);
                free_ast(first_redir);
                parser->has_error = 1;
                return NULL;
            }
            len++;
        }
    }

    ExprNode *simple = make_simple(NODE_SIMPLE, first_redir, args, len);
    free(args);
    return simple;
}

Token p_peek(Parser *parser, int offset) {
    if (parser->pos + offset >= parser->tokens->len) {
        return make_token(TOKEN_EOF, NULL, 0);
    }
    return parser->tokens->data[parser->pos + offset];
}

Token p_previous(Parser *parser) {
    if (parser->pos - 1 < 0) {
        fprintf(stderr, "Parser: p_previous - pos - 1 < 0\n");
        exit(1);
    }
    return parser->tokens->data[parser->pos - 1];
}

int p_check(Parser *parser, TokenType type) {
    return p_peek(parser, 0).type == type;
}

int p_match(Parser *parser, TokenType type) {
    if (!p_check(parser, type)) {
        return 0;
    }
    p_advance(parser);
    return 1;
}

Token *p_advance(Parser *parser) {
    if (parser->pos < parser->tokens->len) {
        (parser->pos)++;
    }
    return &(parser->tokens->data[parser->pos - 1]);
}

void p_expect(Parser *parser, TokenType type) {
    if (!p_match(parser, type)) {
        parser_error(parser, "expected another token");
    }
}

void parser_error(Parser *p, const char *msg) {
    if (!p->has_error) {
        p->has_error = 1;
        fprintf(stderr, "my_shell: syntax error: %s\n", msg);
    }
}
