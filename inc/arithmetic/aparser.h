#pragma once

#include "aast.h"
#include "atoken.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    ATokenlist *tokens;
    int pos;
    int has_error;
    char *error_msg;
} AParser;

void aparser_init(AParser *parser, ATokenlist *tokens);
AToken *aparser_peek(AParser *parser);
AToken *aparser_advance(AParser *parser);
int aparser_check(AParser *parser, ATokenType type);
int aparser_match(AParser *parser, ATokenType type);
void aparser_set_error(AParser *parser, char *msg);

AASTNode *anew_number(int64_t value);
AASTNode *anew_variable(char *name);
AASTNode *anew_unary(ATokenType op, AASTNode *operand);
AASTNode *anew_binary(ATokenType op, AASTNode *left, AASTNode *right);
AASTNode *anew_equal(ATokenType op, char *name, AASTNode *right);

AASTNode *aparser_parse(AParser *parser);

AASTNode *parse_expr(AParser *parser);
AASTNode *parse_equal(AParser *parser);
AASTNode *parse_or(AParser *parser);
AASTNode *parse_and(AParser *parser);
AASTNode *parse_eq(AParser *parser);
AASTNode *parse_rel(AParser *parser);
AASTNode *parse_add(AParser *parser);
AASTNode *parse_mul(AParser *parser);
AASTNode *parse_unary(AParser *parser);
AASTNode *parse_primary(AParser *parser);
