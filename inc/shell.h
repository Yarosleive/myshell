#pragma once

#include <stddef.h>

extern int is_interactive;

void init_shell(void);
int read_shell_line(char *line, size_t cap, int continuation);
int continue_line(char *line);
int strip_line_continuation(char *line);
int run_command_line(char *line, int dump_tokens, int dump_ast);
int run_command_text(const char *text);
int run_shell_loop(void);
