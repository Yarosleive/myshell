#include "expand.h"
#include "vars.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int shell_last_status;

int is_delim(char c) {
    return c == ' ' || c == '\t' || c == '\n';
}

int is_var_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

int is_var_char(char c) {
    return is_var_start(c) || (c >= '0' && c <= '9');
}

char *expand_seg(const TokenSegment *seg) {
    const char *s = seg->text ? seg->text : "";
    int n = seg->length;
    if (seg->mode == SEG_SINGLE) {
        return strndup(s, (size_t)n);
    }

    int cap = n * 2 + 32;
    int len = 0;
    char *out = malloc((size_t)cap);
    if (!out) {
        return NULL;
    }

    for (int i = 0; i < n; ) {
        const char *add = s + i;
        int add_len = 1;
        int step = 1;
        char st[16];

        if (s[i] == '\\' && i + 1 < n && (s[i + 1] == '$' || s[i + 1] == '\\')) {
            add = s + i + 1;
            step = 2;
        } else if (s[i] == '$' && i + 1 < n && s[i + 1] == '?') {
            add_len = snprintf(st, sizeof(st), "%d", shell_last_status);
            add = st;
            step = 2;
        } else if (s[i] == '$' && i + 1 < n && is_var_start(s[i + 1])) {
            int e = i + 2;
            while (e < n && is_var_char(s[e])) {
                e++;
            }
            char *name = strndup(s + i + 1, (size_t)(e - i - 1));
            const char *val = name ? get_var_value(name) : NULL;
            free(name);
            add = val ? val : "";
            add_len = (int)strlen(add);
            step = e - i;
        }

        if (len + add_len + 1 > cap) {
            cap = (cap + add_len + 1) * 2;
            char *t = realloc(out, (size_t)cap);
            if (!t) {
                free(out);
                return NULL;
            }
            out = t;
        }
        memcpy(out + len, add, (size_t)add_len);
        len += add_len;
        i += step;
    }
    out[len] = '\0';
    return out;
}

int push_word(char ***arr, int *n, char *s) {
    char **t = realloc(*arr, sizeof(char *) * (size_t)(*n + 2));
    if (!t) {
        return -1;
    }
    *arr = t;
    (*arr)[(*n)++] = s;
    (*arr)[*n] = NULL;
    return 0;
}

int expand_word_expr(const WordExpr *w, int split, char ***out_words, int *out_count) {
    *out_words = NULL;
    *out_count = 0;
    if (!w) {
        return 0;
    }

    char **words = NULL;
    char *cur = NULL;
    int nw = 0;
    int quoted = 0;

    for (int s = 0; s < (int)w->seg_len; ++s) {
        const TokenSegment *seg = &w->segs[s];
        char *exp = expand_seg(seg);
        if (!exp) {
            free_argv(words);
            free(cur);
            return -1;
        }
        if (seg->mode != SEG_NONE) {
            quoted = 1;
        }

        if (!split || seg->mode != SEG_NONE) {
            int cl = cur ? (int)strlen(cur) : 0;
            int el = (int)strlen(exp);
            char *t = realloc(cur, (size_t)(cl + el + 1));
            if (!t) {
                free(exp);
                free(cur);
                free_argv(words);
                return -1;
            }
            cur = t;
            memcpy(cur + cl, exp, (size_t)el + 1);
            free(exp);
            continue;
        }

        for (char *p = exp; *p; ) {
            if (is_delim(*p)) {
                if (cur || quoted) {
                    char *item = cur ? cur : strdup("");
                    if (!item || push_word(&words, &nw, item) != 0) {
                        free(item);
                        free(exp);
                        free_argv(words);
                        return -1;
                    }
                    cur = NULL;
                    quoted = 0;
                }
                while (*p && is_delim(*p)) {
                    p++;
                }
            } else {
                char *q = p;
                while (*q && !is_delim(*q)) {
                    q++;
                }
                int cl = cur ? (int)strlen(cur) : 0;
                int pl = (int)(q - p);
                char *t = realloc(cur, (size_t)(cl + pl + 1));
                if (!t) {
                    free(exp);
                    free(cur);
                    free_argv(words);
                    return -1;
                }
                cur = t;
                memcpy(cur + cl, p, (size_t)pl);
                cur[cl + pl] = '\0';
                p = q;
            }
        }
        free(exp);
    }

    if (w->seg_len == 0 && w->value) {
        char *item = strdup(w->value);
        if (!item || push_word(&words, &nw, item) != 0) {
            free(item);
            free_argv(words);
            return -1;
        }
    } else if (cur || quoted) {
        char *item = cur ? cur : strdup("");
        if (!item || push_word(&words, &nw, item) != 0) {
            free(item);
            free_argv(words);
            return -1;
        }
    }

    *out_words = words;
    *out_count = nw;
    return 0;
}

char **build_simple_argv(const ExprNode *node, int *out_argc) {
    if (out_argc) {
        *out_argc = 0;
    }
    if (!node || node->type != NODE_SIMPLE || !node->simple.args) {
        return NULL;
    }

    char **argv = NULL;
    int argc = 0;
    for (int i = 0; i < node->simple.argc; ++i) {
        char **ws = NULL;
        int n = 0;
        if (expand_word_expr(&node->simple.args[i], 1, &ws, &n) != 0) {
            free_argv(argv);
            return NULL;
        }
        for (int k = 0; k < n; ++k) {
            if (push_word(&argv, &argc, ws[k]) != 0) {
                for (int r = k; r < n; ++r) {
                    free(ws[r]);
                }
                free(ws);
                free_argv(argv);
                return NULL;
            }
        }
        free(ws);
    }
    if (out_argc) {
        *out_argc = argc;
    }
    return argv;
}

void free_argv(char **argv) {
    if (!argv) {
        return;
    }
    for (int i = 0; argv[i]; ++i) {
        free(argv[i]);
    }
    free(argv);
}
