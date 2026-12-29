#include "../../inc/arithmetic/aparser.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

int is_equal_op(ATokenType type) {
    return type == ATOKEN_EQUAL || type == ATOKEN_PLUS_EQUAL || type == ATOKEN_MINUS_EQUAL ||
           type == ATOKEN_STAR_EQUAL || type == ATOKEN_SLASH_EQUAL || type == ATOKEN_PERCENT_EQUAL;
}

void aparser_init(AParser *parser, ATokenlist *tokens) {
    if (!parser) {
        return;
    }
    parser->tokens = tokens;
    parser->pos = 0;
    parser->has_error = 0;
    parser->error_msg = NULL;
}

AToken *aparser_peek(AParser *parser) {
    if (!parser || !parser->tokens || !parser->tokens->data || parser->tokens->len <= 0) {
        return NULL;
    }
    if (parser->pos >= parser->tokens->len) {
        return &parser->tokens->data[parser->tokens->len - 1];
    }
    return &parser->tokens->data[parser->pos];
}

AToken *aparser_advance(AParser *parser) {
    AToken *token = aparser_peek(parser);
    if (parser && parser->tokens && parser->pos < parser->tokens->len) {
        if (token && token->type != ATOKEN_EOF) {
            parser->pos++;
        }
    }
    return token;
}

int aparser_check(AParser *parser, ATokenType type) {
    AToken *token = aparser_peek(parser);
    return token && token->type == type;
}

int aparser_match(AParser *parser, ATokenType type) {
    if (!aparser_check(parser, type)) {
        return 0;
    }
    aparser_advance(parser);
    return 1;
}

void aparser_set_error(AParser *parser, char *msg) {
    if (!parser || parser->has_error) {
        return;
    }
    parser->has_error = 1;
    parser->error_msg = msg;
    if (!msg) {
        parser->error_msg = "parse error";
    }
}

AASTNode *anew_number(int64_t value) {
    AASTNode *node = calloc(1, sizeof(AASTNode));
    if (!node) {
        return NULL;
    }
    node->type = AAST_NUMBER;
    node->num.value = value;
    return node;
}

AASTNode *anew_variable(char *name) {
    AASTNode *node = calloc(1, sizeof(AASTNode));
    if (!node) {
        return NULL;
    }
    node->type = AAST_VARIABLE;
    node->var.name = strdup(name);
    if (name && !node->var.name) {
        free(node);
        return NULL;
    }
    return node;
}

AASTNode *anew_unary(ATokenType op, AASTNode *operand) {
    AASTNode *node = calloc(1, sizeof(AASTNode));
    if (!node) {
        aast_free(operand);
        return NULL;
    }
    node->type = AAST_UNARY;
    node->unary.op = op;
    node->unary.operand = operand;
    return node;
}

AASTNode *anew_binary(ATokenType op, AASTNode *left, AASTNode *right) {
    AASTNode *node = calloc(1, sizeof(AASTNode));
    if (!node) {
        aast_free(left);
        aast_free(right);
        return NULL;
    }
    node->type = AAST_BINARY;
    node->binary.op = op;
    node->binary.left = left;
    node->binary.right = right;
    return node;
}

AASTNode *anew_equal(ATokenType op, char *name, AASTNode *right) {
    AASTNode *node = calloc(1, sizeof(AASTNode));
    if (!node) {
        aast_free(right);
        return NULL;
    }
    node->type = AAST_EQUAL;
    node->equal.op = op;
    node->equal.name = strdup(name);
    if (name && !node->equal.name) {
        aast_free(right);
        free(node);
        return NULL;
    }
    node->equal.right = right;
    return node;
}

AASTNode *parse_expr(AParser *parser) {
    return parse_equal(parser);
}

// =, +=, -=, *=, /=, %=. Создаёт Aast_equal
AASTNode *parse_equal(AParser *parser) {
    AASTNode *left = parse_or(parser);
    if (!left || parser->has_error) {
        aast_free(left);
        return NULL;
    }
    AToken *token = aparser_peek(parser);
    if (!token || !is_equal_op(token->type)) {
        return left;
    }
    if (left->type != AAST_VARIABLE) {
        aast_free(left);
        aparser_set_error(parser, "assignment requires a variable");
        return NULL;
    }
    ATokenType op = aparser_advance(parser)->type;
    AASTNode *right = parse_equal(parser);
    if (!right || parser->has_error) {
        aast_free(left);
        aast_free(right);
        return NULL;
    }
    AASTNode *node = anew_equal(op, left->var.name, right);
    aast_free(left);
    if (!node) {
        aparser_set_error(parser, "out of memory");
    }
    return node;
}

// ||. Создаёт Aast_binary
AASTNode *parse_or(AParser *parser) {
    AASTNode *left = parse_and(parser);
    if (!left || parser->has_error) {
        aast_free(left);
        return NULL;
    }

    while (aparser_match(parser, ATOKEN_OR)) {
        AASTNode *right = parse_and(parser);
        if (!right || parser->has_error) {
            aast_free(left);
            aast_free(right);
            return NULL;
        }

        AASTNode *node = anew_binary(ATOKEN_OR, left, right);
        if (!node) {
            aparser_set_error(parser, "out of memory");
            return NULL;
        }
        left = node;
    }

    return left;
}

// &&. Создаёт Aast_binary
AASTNode *parse_and(AParser *parser) {
    AASTNode *left = parse_eq(parser);
    if (!left || parser->has_error) {
        aast_free(left);
        return NULL;
    }

    while (aparser_match(parser, ATOKEN_AND)) {
        AASTNode *right = parse_eq(parser);
        if (!right || parser->has_error) {
            aast_free(left);
            aast_free(right);
            return NULL;
        }

        AASTNode *node = anew_binary(ATOKEN_AND, left, right);
        if (!node) {
            aparser_set_error(parser, "out of memory");
            return NULL;
        }
        left = node;
    }

    return left;
}

// ==, != Создаёт Aast_binary
AASTNode *parse_eq(AParser *parser) {
    AASTNode *left = parse_rel(parser);
    if (!left || parser->has_error) {
        aast_free(left);
        return NULL;
    }

    while (aparser_check(parser, ATOKEN_EQUAL_EQUAL) || aparser_check(parser, ATOKEN_BANG_EQUAL)) {
        ATokenType op = aparser_advance(parser)->type;
        AASTNode *right = parse_rel(parser);
        if (!right || parser->has_error) {
            aast_free(left);
            aast_free(right);
            return NULL;
        }

        AASTNode *node = anew_binary(op, left, right);
        if (!node) {
            aparser_set_error(parser, "out of memory");
            return NULL;
        }
        left = node;
    }

    return left;
}

// < <= > >=  Создаёт Aast_binary
AASTNode *parse_rel(AParser *parser) {
    AASTNode *left = parse_add(parser);
    if (!left || parser->has_error) {
        aast_free(left);
        return NULL;
    }

    while (aparser_check(parser, ATOKEN_LESS) || aparser_check(parser, ATOKEN_LESS_EQUAL) ||
           aparser_check(parser, ATOKEN_GREATER) || aparser_check(parser, ATOKEN_GREATER_EQUAL)) {
        ATokenType op = aparser_advance(parser)->type;
        AASTNode *right = parse_add(parser);
        if (!right || parser->has_error) {
            aast_free(left);
            aast_free(right);
            return NULL;
        }

        AASTNode *node = anew_binary(op, left, right);
        if (!node) {
            aparser_set_error(parser, "out of memory");
            return NULL;
        }
        left = node;
    }

    return left;
}

// + -  Создаёт Aast_binary
AASTNode *parse_add(AParser *parser) {
    AASTNode *left = parse_mul(parser);
    if (!left || parser->has_error) {
        aast_free(left);
        return NULL;
    }

    while (aparser_check(parser, ATOKEN_PLUS) || aparser_check(parser, ATOKEN_MINUS)) {
        ATokenType op = aparser_advance(parser)->type;
        AASTNode *right = parse_mul(parser);
        if (!right || parser->has_error) {
            aast_free(left);
            aast_free(right);
            return NULL;
        }

        AASTNode *node = anew_binary(op, left, right);
        if (!node) {
            aparser_set_error(parser, "out of memory");
            return NULL;
        }
        left = node;
    }

    return left;
}

// * / %  Создаёт Aast_binary
AASTNode *parse_mul(AParser *parser) {
    AASTNode *left = parse_unary(parser);
    if (!left || parser->has_error) {
        aast_free(left);
        return NULL;
    }

    while (aparser_check(parser, ATOKEN_STAR) || aparser_check(parser, ATOKEN_SLASH) ||
           aparser_check(parser, ATOKEN_PERCENT)) {
        ATokenType op = aparser_advance(parser)->type;
        AASTNode *right = parse_unary(parser);
        if (!right || parser->has_error) {
            aast_free(left);
            aast_free(right);
            return NULL;
        }

        AASTNode *node = anew_binary(op, left, right);
        if (!node) {
            aparser_set_error(parser, "out of memory");
            return NULL;
        }
        left = node;
    }

    return left;
}

// + - ! Создаёт Aast_unary
AASTNode *parse_unary(AParser *parser) {
    if (aparser_check(parser, ATOKEN_PLUS) || aparser_check(parser, ATOKEN_MINUS) ||
        aparser_check(parser, ATOKEN_BANG)) {
        ATokenType op = aparser_advance(parser)->type;
        // решаем случай +--+12
        AASTNode *operand = parse_unary(parser);
        if (!operand || parser->has_error) {
            aast_free(operand);
            return NULL;
        }

        AASTNode *node = anew_unary(op, operand);
        if (!node) {
            aparser_set_error(parser, "out of memory");
            return NULL;
        }
        return node;
    }

    return parse_primary(parser);
}

//  Число или переменная
AASTNode *parse_primary(AParser *parser) {
    AToken *token = aparser_peek(parser);
    if (!token) {
        aparser_set_error(parser, "unexpected end of input");
        return NULL;
    }

    if (token->type == ATOKEN_NUMBER) {
        int64_t val = (int64_t)token->value;
        aparser_advance(parser);
        AASTNode *node = anew_number(val);
        if (!node) {
            aparser_set_error(parser, "out of memory");
        }
        return node;
    }

    if (token->type == ATOKEN_IDENT) {
        aparser_advance(parser);
        AASTNode *node = anew_variable(token->data);
        if (!node) {
            aparser_set_error(parser, "out of memory");
        }
        return node;
    }

    if (token->type == ATOKEN_LPAREN) {
        aparser_advance(parser);
        AASTNode *inner = parse_expr(parser);
        if (!inner || parser->has_error) {
            aast_free(inner);
            return NULL;
        }
        if (!aparser_match(parser, ATOKEN_RPAREN)) {
            aast_free(inner);
            aparser_set_error(parser, "expected ')'");
            return NULL;
        }
        return inner;
    }

    aparser_set_error(parser, "unexpected token");
    return NULL;
}

AASTNode *aparser_parse(AParser *parser) {
    if (!parser || !parser->tokens || !parser->tokens->data || parser->tokens->len == 0) {
        aparser_set_error(parser, "empty token list");
        return NULL;
    }

    if (parser->tokens->data[0].type == ATOKEN_EOF) {
        aparser_set_error(parser, "empty expression");
        return NULL;
    }

    AASTNode *root = parse_expr(parser);
    if (parser->has_error) {
        aast_free(root);
        return NULL;
    }
    if (!aparser_check(parser, ATOKEN_EOF)) {
        aast_free(root);
        aparser_set_error(parser, "unexpected token after expression");
        return NULL;
    }
    return root;
}
