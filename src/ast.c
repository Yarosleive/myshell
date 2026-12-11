#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "lexer.h"
#include "parser.h"
#include "executor.h"
#include "ast.h"

const char *binary_op_name(OpType op) {
    switch (op) {
        case OP_OR_IF: return "||";
        case OP_AND_IF: return "&&";
        case OP_SEMICOLON: return ";";
        case OP_PIPE: return "|";
        case OP_PIPE_ERR: return "|&";
        case OP_AMPERSAND: return "&";
        default: return "?";
    }
}

const char *redir_op_name(RedirOp op) {
    switch (op) {
        case REDIR_LESS: return "<";
        case REDIR_GREATER: return ">";
        case REDIR_GG: return ">>";
        case REDIR_LESS_GREATER: return "<>";
        case REDIR_AMPERSAND_GREATER: return "&>";
        case REDIR_AMPERSAND_GG: return "&>>";
        default: return "?";
    }
}

void print_ast(ExprNode *node, int indent) {
    if (node == NULL) return;

    for (int i = 0; i < indent; i++) {
        printf("  ");
    }

    switch (node->type) {
        case NODE_LIST:
            printf("NODE_LIST (op: %s)\n", binary_op_name(node->binary.op));
            print_ast(node->binary.left, indent + 1);
            print_ast(node->binary.right, indent + 1);
            break;

        case NODE_AND_OR:
            printf("NODE_AND_OR (op: %s)\n", binary_op_name(node->binary.op));
            print_ast(node->binary.left, indent + 1);
            print_ast(node->binary.right, indent + 1);
            break;

        case NODE_PIPELINE:
            printf("NODE_PIPELINE (op: %s)\n", binary_op_name(node->binary.op));
            print_ast(node->binary.left, indent + 1);
            print_ast(node->binary.right, indent + 1);
            break;

        case NODE_SIMPLE:
            printf("NODE_SIMPLE (argc: %d)\n", node->simple.argc);
            for (int i = 0; i < node->simple.argc; i++) {
                for (int j = 0; j <= indent; j++) {
                    printf("  ");
                }
                printf("arg[%d]: \"%s\"\n", i, node->simple.args[i]);
            }
            if (node->simple.redirs) {
                for (int j = 0; j <= indent; j++) {
                    printf("  ");
                }
                printf("Redirections:\n");
                print_ast(node->simple.redirs, indent + 2);
            }
            break;

        case NODE_REDIR:
            printf("NODE_REDIR (op: %s, file: \"%s\")\n", redir_op_name(node->redir.op), node->redir.fname ? node->redir.fname : "NULL");
            if (node->redir.next) {
                print_ast(node->redir.next, indent);
            }
            break;

        case NODE_SUBSHELL:
            printf("NODE_SUBSHELL\n");
            for (int j = 0; j <= indent; j++) {
                printf("  ");
            }
                
            printf("Inner AST:\n");
            print_ast(node->subshell.inner, indent + 2);
            if (node->subshell.redirs) {
                for (int j = 0; j <= indent; j++) {
                    printf("  ");
                }
                printf("Redirections:\n");
                print_ast(node->subshell.redirs, indent + 2);
            }
            break;

        case NODE_ARG:
            printf("NODE_ARG\n");
            break;

        default:
            printf("UNKNOWN_NODE\n");
            break;
    }
}

void free_ast(ExprNode *node) {
    if (!node) return;
    switch (node->type) {
        case NODE_LIST:
        case NODE_AND_OR:
        case NODE_PIPELINE:
            free_ast(node->binary.left);
            free_ast(node->binary.right);
            break;
        case NODE_SIMPLE:
            free_ast(node->simple.redirs);
            for (int i = 0; i < node->simple.argc; ++i) {
                free(node->simple.args[i]);
            }
            free(node->simple.args);\
            break;
        case NODE_REDIR:
            free_ast(node->redir.next);
            free(node->redir.fname);
            break;
        case NODE_SUBSHELL:
            free_ast(node->subshell.inner);
            free_ast(node->subshell.redirs);
            break;
        case NODE_ARG:
            free(node->word.value);
            break;
    }
    free(node);
}
