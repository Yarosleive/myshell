#pragma once

#include "ast.h"

void set_signals_on_default(void);

int execute(ExprNode *node, int bg, char *cmd_line);
int execute_list(ExprNode *node, int bg, char *cmd_line);
int execute_and_or(ExprNode *node, int bg, char *cmd_line);
int execute_pipeline(ExprNode *node, int bg, char *cmd_line);
int execute_simple(ExprNode *node, int bg, char *cmd_line);
int execute_subshell(ExprNode *node, int bg, char *cmd_line);
int execute_not(ExprNode *node, int bg, char *cmd_line);
int execute_group(ExprNode *node, int bg, char *cmd_line);
int execute_time(ExprNode *node, int bg, char *cmd_line);