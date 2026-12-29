#pragma once

#include "atoken.h"
#include <stdint.h>

typedef enum { AAST_NUMBER, AAST_VARIABLE, AAST_UNARY, AAST_BINARY, AAST_EQUAL } AASTNodeType;

typedef struct AASTNode AASTNode;

struct AASTNode {
    AASTNodeType type;
    union {
        struct {
            int64_t value;
        } num;
        struct {
            char *name;
        } var;
        struct {
            ATokenType op;
            AASTNode *operand;
        } unary;
        struct {
            ATokenType op;
            AASTNode *left;
            AASTNode *right;
        } binary;
        struct {
            ATokenType op;
            char *name;
            AASTNode *right;
        } equal;
    };
};

AASTNode *anew_number(int64_t value);
AASTNode *anew_variable(char *name);
AASTNode *anew_unary(ATokenType op, AASTNode *operand);
AASTNode *anew_binary(ATokenType op, AASTNode *left, AASTNode *right);
AASTNode *anew_equal(ATokenType op, char *name, AASTNode *right);

void aast_free(AASTNode *root);

AASTNode *aast_create(char *input, char **out_error);
