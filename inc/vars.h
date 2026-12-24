#pragma once

#include <stdint.h>
#include <stddef.h>



typedef struct VarNode {
    char *name;
    char *value;
    int exported; // нужно ли передавать переменную в окружение дочерним процессам
    struct VarNode *next;
} VarNode;

typedef struct { // хэщ-таблица
    VarNode **buckets;
    int capacity;
    int count;
} VarTable;

extern char **environ;
extern VarTable vars;

uint64_t hash(const char *s);

void init_var_table(void);
void load_env(void);
VarNode *make_var_node(char *name, char *value);
void free_var_node(VarNode *var);
void free_var_table(void);
int var_name_is_ok(char *name);
char *get_var_value(char *name);
int set_var_value(char *name, char *value);
int delete_var(char *name);
void rehash_table(int new_cap);
VarNode *find_var_by_name(char *name);
int set_var_exported(char *name);
int count_exported_vars(void);
char **build_envp(void);
int exec_with_env(char *file, char **argv, char **envp);
void free_envp(char **envp);
