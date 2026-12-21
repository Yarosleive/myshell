#include "arithmetic/aast.h"
#include "arithmetic/alexer.h"
#include "arithmetic/aparser.h"

#include <stdlib.h>

void aast_free(AASTNode *root) {
    if (!root) {
        return;
    }
    switch (root->type) {
        case AAST_NUMBER:
            break;
        case AAST_VARIABLE:
            free(root->var.name);
            break;
        case AAST_UNARY:
            aast_free(root->unary.operand);
            break;
        case AAST_BINARY:
            aast_free(root->binary.left);
            aast_free(root->binary.right);
            break;
        case AAST_EQUAL:
            free(root->equal.name);
            aast_free(root->equal.right);
            break;
    }
    free(root);
}

AASTNode *aast_create(char *input, char **out_error) {
    if (out_error) {
        *out_error = NULL;
    }
    ATokenlist tokens = alexer_tokenize(input);
    if (!tokens.data || tokens.len == 0) {
        if (out_error) {
            *out_error = "failed to tokenize expression";
        }
        atokenlist_free(&tokens);
        return NULL;
    }
    AParser parser;
    aparser_init(&parser, &tokens);
    AASTNode *root = aparser_parse(&parser);
    if (parser.has_error && out_error) {
        *out_error = parser.error_msg;
    }
    atokenlist_free(&tokens);
    return root;
}
