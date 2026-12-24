#pragma once

#include "ast.h"
#include "token.h"


char *expand_seg(TokenSegment *seg);
int push_word(char ***arr, int *n, char *s);

int expand_word_expr(WordExpr *word, int split_fields, char ***out_words, int *out_count);

char **build_simple_argv(ExprNode *simple_node, int *out_argc);

void free_argv(char **argv);
