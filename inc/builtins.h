#pragma once
#include <stdlib.h>

typedef int (*builtit_func_t)(char **args);

typedef struct {
    char *name;
    builtit_func_t func;
} Builtin;

int builtin_cd(char **args);
int builtin_exit(char **args);
int builtin_exec(char **args);
int builtin_pwd(char ** args);
int builtin_echo(char **args);
int builtin_help(char **args);
int builtin_jobs(char **args);
int builtin_fg(char **args);
int builtin_bg(char **args);
int builtin_kill(char **args);
int builtin_wait(char **args);
int builtin_umask(char **args);
int builtin_disown(char **args);
int builtin_test(char **args);
int builtin_let(char **args);

int builtin_set(char **args);

extern Builtin builtins[];

int execute_builtin(char **args);
int builtin_unset(char **args);
int builtin_export(char **args);

int builtin_ulimit(char **args);