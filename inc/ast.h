#pragma once

#include <stddef.h>
#include "token.h"

// типы узлов дерева
typedef enum {
    NODE_LIST,
    NODE_AND_OR,
    NODE_PIPELINE,
    NODE_SIMPLE,
    NODE_ARG,
    NODE_SUBSHELL,
    NODE_REDIR,
    NODE_NOT,
    NODE_TIME,
    NODE_GROUP
} NodeType;

typedef enum {
    OP_OR_IF,
    OP_AND_IF,
    OP_SEMICOLON,
    OP_PIPE,
    OP_PIPE_ERR,
    OP_AMPERSAND
} OpType;

typedef enum {
    REDIR_LESS,
    REDIR_GREATER,
    REDIR_GG,
    REDIR_LESS_GREATER,
    REDIR_AMPERSAND_GREATER,
    REDIR_AMPERSAND_GG,
    REDIR_INVALID
} RedirOp;

// слово, состоящее из сегментов
typedef struct {
    TokenSegment *segs;
    int seg_len;
    char *value;
} WordExpr;

typedef struct ExprNode {
    NodeType type;
    union {
        struct {
            struct ExprNode *left;
            struct ExprNode *right;
            OpType op;
        } binary;

        struct {
            struct ExprNode *redirs;
            WordExpr *args; // массив слов с сохранёнными режимами сегментов
            int argc;
        } simple;

        struct {
            struct ExprNode *next;
            WordExpr fname; // имя файла/дескриптора с режимами сегментов
            RedirOp op;
        } redir;

        struct {
            struct ExprNode *inner;
            struct ExprNode *redirs;
        } subshell;

        struct {
            struct ExprNode *inner;
            struct ExprNode *redirs;
        } group;

        struct {
            struct ExprNode *inner;
        } not_expr;

        struct {
            struct ExprNode *inner;
        } time_expr;

        struct {
            WordExpr word;
        } word;
    };
} ExprNode;

void free_word_expr(WordExpr *w);
char *binary_op_name(OpType op);
char *redir_op_name(RedirOp op);
void print_ast(ExprNode *node, int indent);
void free_ast(ExprNode *node);
