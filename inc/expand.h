#pragma once

#include "ast.h"
#include "token.h"

// Раскрывает WordExpr по правилам кавычек, $name, $? и \$;
// при split_fields != 0 разбивает некавыченные части по пробелу, табуляции и '\n'.
int expand_word_expr(const WordExpr *word, int split_fields, char ***out_words, int *out_count);

// Собирает NULL-терминированный argv для NODE_SIMPLE из массива WordExpr.
char **build_simple_argv(const ExprNode *simple_node, int *out_argc);

// Освобождает NULL-терминированный массив строк, созданный expand_word_expr или build_simple_argv.
void free_argv(char **argv);
