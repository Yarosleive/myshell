#include "vars.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <unistd.h>
#include <errno.h>

#define INIT_VAR_TABLE_SIZE 32

VarTable vars;

uint64_t hash(const char *s) { // djb2a
    uint64_t h = 5381ULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        h = ((h << 5) + h) ^ (uint64_t)(*p);
    }
    return h;
}

void init_var_table(void) {
    vars.capacity = INIT_VAR_TABLE_SIZE;
    // calloc, чтобы пустые указ-ли были NULL
    vars.buckets = calloc(INIT_VAR_TABLE_SIZE, sizeof(VarNode *));
    if (vars.buckets == NULL) {
        perror("calloc");
        exit(1);
    }
    vars.count = 0;

    load_env();
}

// копируем из environ в таблицу переменных унаследованные переменные окружения
void load_env(void) {
    if (environ == NULL) {
        return;
    }
    // В environ переменные хранятся в виде ИМЯ=ЗНАЧЕНИЕ
    for (int i = 0; environ[i] != NULL; ++i) {
        char *entry = environ[i];
        char *eq = strchr(entry, '=');
        if (eq == NULL || eq == entry) {
            continue;
        }

        int name_len = eq - entry;
        char *name = malloc(sizeof(char) * (name_len + 1));
        if (name == NULL) {
            perror("malloc");
            exit(1);
        }

        memcpy(name, entry, name_len);
        name[name_len] = '\0';

        char *value = eq + 1;
        if (var_name_is_ok(name)) {
            set_var_value(name, value);
            VarNode *node = find_var_by_name(name);
            if (node != NULL) {
                node->exported = 1;
            }
        }
        free(name);
    }
}

// создаём ноду переменной
VarNode *make_var_node(char *name, char *value) {
    VarNode *var = malloc(sizeof(VarNode));
    if (var == NULL) {
        perror("malloc");
        exit(1);
    }
    var->name = strdup(name);
    var->value = strdup(value);
    var->exported = 0;
    var->next = NULL;

    return var;
}

// чистим ноду переменной
void free_var_node(VarNode *var) {
    VarNode *prev = NULL;
    VarNode *cur = var;
    while (cur != NULL) {
        prev = cur;
        cur = cur->next;
        free(prev->name);
        free(prev->value);
        free(prev);
    }
}

// чистим таблицу
void free_var_table(void) {
    for (int i = 0; i < vars.capacity; ++i) {
        if (vars.buckets[i] != NULL) {
            free_var_node(vars.buckets[i]);
        }
    }
    free(vars.buckets);
}

// 1 - ok, 0 - not ok
int var_name_is_ok(char *name) {
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    int len = strlen(name);
    if (!isalpha(name[0]) && name[0] != '_') {
        return 0;
    }
    for (int i = 1; i < len; ++i) {
        if (!isalnum(name[i]) && name[i] != '_') {
            return 0;
        }
    }
    return 1;
}

// Получаем значение переменной
char *get_var_value(char *name) {
    int ind = hash(name) % vars.capacity;
    VarNode *cur = vars.buckets[ind];
    while (cur != NULL) {
        if (strcmp(name, cur->name) == 0) {
            return cur->value;
        }
        cur = cur->next;
    }
    return NULL;
}

// -1 - name error, 0 - added new var or modified existing var
int set_var_value(char *name, char *value) {
    if (!var_name_is_ok(name)) {
        fprintf(stderr,
                "Error: incorrect variable name. Should contain [A-Za-z_][A-Za-z0-9_]* only\n");
        return -1;
    }
    int ind = hash(name) % vars.capacity;
    VarNode *cur = vars.buckets[ind]; // находим ячеку по хэшу
    VarNode *prev = NULL;
    // проходимся по списку
    while (cur != NULL) {
        if (strcmp(name, cur->name) == 0) {
            free(cur->value);
            cur->value = strdup(value);
            return 0;
        }
        prev = cur;
        cur = cur->next;
    }

    if (prev == NULL) { // 1-я нода в ячейке
        vars.buckets[ind] = make_var_node(name, value);
    } else { // добавление в список
        prev->next = make_var_node(name, value);
    }

    ++(vars.count);

    // таблица заполнена на 3/4 - рехэш и увеличение
    if ((vars.count + 1) * 4 >= 3 * vars.capacity) {
        rehash_table(vars.capacity * 2);
    }

    return 0;
}

// 0 - deleted, 1 - not deleted
int delete_var(char *name) {
    int ind = hash(name) % vars.capacity;

    VarNode *prev = NULL;
    VarNode *cur = vars.buckets[ind];
    while (cur != NULL) {
        if (strcmp(cur->name, name) == 0) {
            if (prev == NULL) {
                vars.buckets[ind] = cur->next;
            } else {
                prev->next = cur->next;
            }
            free(cur->name);
            free(cur->value);
            free(cur);
            --(vars.count);
            return 0;
        }
        prev = cur;
        cur = cur->next;
    }

    return 1;
}

// создаём новую таблицу, заполняем её, делаем основной, удаляем старую
void rehash_table(int new_cap) {
    VarNode **new_buckets = calloc(new_cap, sizeof(VarNode *));
    if (new_buckets == NULL) {
        perror("malloc");
        exit(1);
    }
    for (int i = 0; i < vars.capacity; ++i) {
        VarNode *cur = vars.buckets[i];
        while (cur != NULL) {
            VarNode *next = cur->next;
            int ind = hash(cur->name) % new_cap;
            cur->next = new_buckets[ind];
            new_buckets[ind] = cur;
            cur = next;
        }
    }

    free(vars.buckets);
    vars.buckets = new_buckets;
    vars.capacity = new_cap;
}

// поиск переменной по имени
VarNode *find_var_by_name(char *name) {
    int ind = hash(name) % vars.capacity;
    VarNode *cur = vars.buckets[ind];
    while (cur != NULL) {
        if (strcmp(cur->name, name) == 0) {
            return cur;
        }
        cur = cur->next;
    }
    return NULL;
}

// устанавливаем переменной флаг "exported"
int set_var_exported(char *name) {
    VarNode *var = find_var_by_name(name);
    if (var == NULL) {
        fprintf(stderr, "Error: No variable called %s\n", name);
        return 1;
    }
    var->exported = 1;
    return 0;
}

// подсчёт экпортрованных переменных
int count_exported_vars(void) {
    int n = 0;
    for (int i = 0; i < vars.capacity; ++i) {
        VarNode *cur = vars.buckets[i];
        while (cur != NULL) {
            if (cur->exported) {
                ++n;
            }
            cur = cur->next;
        }
    }
    return n;
}

// создаём массив строк окружения по шаблому ИМЯ=ЗНАЧЕНИЕ
char **build_envp(void) {
    int n = count_exported_vars();
    char **envp = malloc(sizeof(char *) * (n + 1));
    if (envp == NULL) {
        perror("calloc");
        return NULL;
    }
    int idx = 0;
    for (int i = 0; i < vars.capacity; ++i) {
        VarNode *cur = vars.buckets[i];
        while (cur != NULL) {
            if (cur->exported == 0) {
                cur = cur->next;
                continue;
            }
            size_t name_len = strlen(cur->name);
            size_t val_len = strlen(cur->value);
            char *entry = malloc(name_len + val_len + 2); // = и \0
            if (entry == NULL) {
                perror("malloc");
                for (int j = 0; j < idx; ++j) {
                    free(envp[j]);
                }
                free(envp);
                return NULL;
            }
            memcpy(entry, cur->name, name_len);
            entry[name_len] = '=';
            memcpy(entry + name_len + 1, cur->value, val_len + 1);
            envp[idx++] = entry;

            cur = cur->next;
        }
    }
    envp[idx] = NULL;
    return envp;
}

// освобождаем массив строк
void free_envp(char **envp) {
    if (envp == NULL) {
        return;
    }
    for (size_t i = 0; envp[i] != NULL; ++i) {
        free(envp[i]);
    }
    free(envp);
}

// Запускает команду с переданным окружением, сохраняя старое при ошибке.
int exec_with_env(char *file, char **argv, char **envp) {
    char **old_env = environ;
    environ = envp;
    execvp(file, argv);
    int saved_errno = errno;
    environ = old_env;
    errno = saved_errno;
    return -1;
}
