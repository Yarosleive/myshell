#include "arithmetic/aeval.h"
#include "vars.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

int eval_error(char **out_error, char *message) {
    if (out_error) {
        *out_error = message;
    }
    return -1;
}

int shell_var_get(char *name, int64_t *out, char **error) {
    char *raw = get_var_value((char *)name);
    if (!raw || !*raw) {
        *out = 0;
        return 0;
    }
    errno = 0;
    char *end = NULL;
    int64_t value = strtoll(raw, &end, 10);
    if (errno == ERANGE || end == raw || *end) {
        return eval_error(error, "variable value is not a valid integer");
    }
    *out = (int64_t)value;
    return 0;
}

int shell_var_set(char *name, int64_t value, char **error) {
    char buf[32];
    int len = snprintf(buf, sizeof(buf), "%" PRId64, value);
    if (len < 0 || len >= (int)sizeof(buf) || set_var_value(name, buf) != 0) {
        return eval_error(error, "failed to set variable");
    }
    return 0;
}

int eval_binary_op(ATokenType op, int64_t left, int64_t right, int64_t *out, char **error) {
    switch (op) {
        case ATOKEN_PLUS:
            *out = left + right;
            break;
        case ATOKEN_MINUS:
            *out = left - right;
            break;
        case ATOKEN_STAR:
            *out = left * right;
            break;
        case ATOKEN_SLASH:
        case ATOKEN_PERCENT:
            if (right == 0) {
                return eval_error(error, "division by zero");
            }
            if (op == ATOKEN_SLASH) {
                *out = left / right;
            } else {
                *out = left % right;
            }
            break;
        case ATOKEN_LESS:
            *out = left < right;
            break;
        case ATOKEN_LESS_EQUAL:
            *out = left <= right;
            break;
        case ATOKEN_GREATER:
            *out = left > right;
            break;
        case ATOKEN_GREATER_EQUAL:
            *out = left >= right;
            break;
        case ATOKEN_EQUAL_EQUAL:
            *out = left == right;
            break;
        case ATOKEN_BANG_EQUAL:
            *out = left != right;
            break;
        default:
            return eval_error(error, "unsupported binary operator");
    }
    return 0;
}

int eval_node(AASTNode *node, int64_t *out, char **error) {
    if (!node) {
        return eval_error(error, "empty expression");
    }
    int64_t left = 0;
    int64_t right = 0;
    switch (node->type) {
        case AAST_NUMBER:
            *out = node->num.value;
            return 0;
        case AAST_VARIABLE:
            return shell_var_get(node->var.name, out, error);
        case AAST_UNARY:
            if (eval_node(node->unary.operand, &left, error) != 0) {
                return -1;
            }
            if (node->unary.op == ATOKEN_PLUS) {
                *out = left;
            } else if (node->unary.op == ATOKEN_MINUS) {
                *out = -left;
            } else if (node->unary.op == ATOKEN_BANG) {
                *out = !left;
            } else {
                return eval_error(error, "unsupported unary operator");
            }
            return 0;
        case AAST_BINARY:
            if (eval_node(node->binary.left, &left, error) != 0) {
                return -1;
            }
            if (node->binary.op == ATOKEN_AND && !left) {
                *out = 0;
                return 0;
            }
            if (node->binary.op == ATOKEN_OR && left) {
                *out = 1;
                return 0;
            }
            if (eval_node(node->binary.right, &right, error) != 0) {
                return -1;
            }
            if (node->binary.op == ATOKEN_AND || node->binary.op == ATOKEN_OR) {
                *out = right != 0;
                return 0;
            }
            return eval_binary_op(node->binary.op, left, right, out, error);
        case AAST_EQUAL: {
            if (eval_node(node->equal.right, &right, error) != 0) {
                return -1;
            }
            int64_t value = right;
            if (node->equal.op != ATOKEN_EQUAL) {
                if (shell_var_get(node->equal.name, &left, error) != 0) {
                    return -1;
                }
                ATokenType op;
                // var += 2 переходит в var = var + 2
                switch (node->equal.op) {
                    case ATOKEN_PLUS_EQUAL:
                        op = ATOKEN_PLUS;
                        break;
                    case ATOKEN_MINUS_EQUAL:
                        op = ATOKEN_MINUS;
                        break;
                    case ATOKEN_STAR_EQUAL:
                        op = ATOKEN_STAR;
                        break;
                    case ATOKEN_SLASH_EQUAL:
                        op = ATOKEN_SLASH;
                        break;
                    case ATOKEN_PERCENT_EQUAL:
                        op = ATOKEN_PERCENT;
                        break;
                    default:
                        return eval_error(error, "unsupported assignment operator");
                }
                if (eval_binary_op(op, left, right, &value, error) != 0) {
                    return -1;
                }
            }
            if (shell_var_set(node->equal.name, value, error) != 0) {
                return -1;
            }
            *out = value;
            return 0;
        }
    }
    return eval_error(error, "unknown AST node");
}

int aast_evaluate(AASTNode *root, int64_t *out_value, char **out_error) {
    if (out_error) {
        *out_error = NULL;
    }
    int64_t value = 0;
    int status = eval_node(root, &value, out_error);
    if (status == 0 && out_value) {
        *out_value = value;
    }
    return status;
}
