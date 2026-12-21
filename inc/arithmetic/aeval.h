#pragma once

#include "aast.h"


int eval_node(const AASTNode *node, int64_t *out, char **error);
int eval_binary_op(ATokenType op, int64_t left, int64_t right, int64_t *out, char **error);
int shell_var_set(char *name, int64_t value, char **error);
int shell_var_get(char *name, int64_t *out, char **error);
int aast_evaluate(const AASTNode *root, int64_t *out_value, char **out_error);
