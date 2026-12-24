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

char *seg_mode_name(SegmentMode mode) {
    switch (mode) {
        case SEG_SINGLE:
            return "SINGLE";
        case SEG_DOUBLE:
            return "DOUBLE";
        case SEG_NONE:
            return "NONE";
        default:
            return "NONE";
    }
}

char *word_expr_text(const WordExpr *w) {
    if (!w) {
        return "NULL";
    }
    
    if (w->value) {
        return w->value;
    }
    if (w->seg_len == 0) {
        return "";
    }
    return "<segs>";
}

void free_word_expr(WordExpr *w) {
    if (!w) return;
    if (w->segs) {
        for (int i = 0; i < w->seg_len; ++i) {
            free(w->segs[i].text);
            w->segs[i].text = NULL;
            w->segs[i].length = 0;
        }
        free(w->segs);
        w->segs = NULL;
    }
    w->seg_len = 0;
    free(w->value);
    w->value = NULL;
}

char *binary_op_name(OpType op) {
    switch (op) {
        case OP_OR_IF:
            return "||";
        case OP_AND_IF:
            return "&&";
        case OP_SEMICOLON:
            return ";";
        case OP_PIPE:
            return "|";
        case OP_PIPE_ERR:
            return "|&";
        case OP_AMPERSAND:
            return "&";
        default:
            return "?";
    }
}

char *redir_op_name(RedirOp op) {
    switch (op) {
        case REDIR_LESS:
            return "<";
        case REDIR_GREATER:
            return ">";
        case REDIR_GG:
            return ">>";
        case REDIR_LESS_GREATER:
            return "<>";
        case REDIR_AMPERSAND_GREATER:
            return "&>";
        case REDIR_AMPERSAND_GG:
            return "&>>";
        default:
            return "?";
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
                WordExpr *arg = &node->simple.args[i];
                for (int j = 0; j <= indent; j++) {
                    printf("  ");
                }
                printf("arg[%d]: \"%s\" (segs: %d)\n", i, word_expr_text(arg), arg->seg_len);
                for (int s = 0; s < arg->seg_len; ++s) {
                    for (int j = 0; j <= indent + 1; j++) {
                        printf("  ");
                    }
                    printf("[%s] \"%s\"\n",
                           seg_mode_name(arg->segs[s].mode),
                           arg->segs[s].text ? arg->segs[s].text : "");
                }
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
            printf("NODE_REDIR (op: %s, file: \"%s\")\n",
                   redir_op_name(node->redir.op),
                   word_expr_text(&node->redir.fname));
            if (node->redir.next) {
                print_ast(node->redir.next, indent);
            }
            break;

        case NODE_GROUP:
            printf("NODE_GROUP\n");
            print_ast(node->group.inner, indent + 1);
            if (node->group.redirs) {
                print_ast(node->group.redirs, indent + 1);
            }
            break;

        case NODE_TIME:
            printf("NODE_TIME\n");
            print_ast(node->time_expr.inner, indent + 1);
            break;
        case NODE_NOT:
            printf("NODE_NOT\n");
            print_ast(node->not_expr.inner, indent + 1);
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
            printf("NODE_ARG: \"%s\" (segs: %d)\n",
                   word_expr_text(&node->word.word),
                   node->word.word.seg_len);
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
            if (node->simple.args) {
                for (int i = 0; i < node->simple.argc; ++i) {
                    free_word_expr(&node->simple.args[i]);
                }
                free(node->simple.args);
            }
            break;
        case NODE_REDIR:
            free_ast(node->redir.next);
            free_word_expr(&node->redir.fname);
            break;
        case NODE_GROUP:
            free_ast(node->group.inner);
            free_ast(node->group.redirs);
            break;
        case NODE_SUBSHELL:
            free_ast(node->subshell.inner);
            free_ast(node->subshell.redirs);
            break;
        case NODE_ARG:
            free_word_expr(&node->word.word);
            break;
        case NODE_TIME:
            free_ast(node->time_expr.inner);
            break;
        case NODE_NOT:
            free_ast(node->not_expr.inner);
            break;
    }
    free(node);
}
