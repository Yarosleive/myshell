#include "../../inc/arithmetic/atoken.h"
#include <stdlib.h>

int atokenlist_push(ATokenlist *list, AToken token) {
    if (!list) {
        return -1;
    }
    if (list->len >= list->cap) {
        int new_cap = 4;
        if (list->cap != 0) {
            new_cap = list->cap * 2;
        }
        AToken *new_data = realloc(list->data, sizeof(AToken) * new_cap);
        if (!new_data) {
            return -1;
        }
        list->data = new_data;
        list->cap = new_cap;
    }
    list->data[list->len++] = token;
    return 0;
}

void atokenlist_free(ATokenlist *list) {
    if (!list) {
        return;
    }
    for (int i = 0; i < list->len; i++) {
        free(list->data[i].data);
        list->data[i].data = NULL;
    }
    free(list->data);
    list->data = NULL;
    list->len = 0;
    list->cap = 0;
}
