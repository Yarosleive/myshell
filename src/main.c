#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <errno.h>

#include "lexer.h"
#include "parser.h"
#include "executor.h"
#include "jobs.h"
#include "ast.h"

#define MAX_LINE 2048

int is_interactive = 0;

int write_terminal(const char *text, size_t length) {
    while (length > 0) {
        ssize_t written = write(STDERR_FILENO, text, length);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        text += written;
        length -= (size_t)written;
    }
    return 0;
}

void make_prompt(char *prompt, size_t cap, int continuation) {
    if (continuation) {
        snprintf(prompt, cap, "> ");
        return;
    }

    char cwd[4096];
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        snprintf(prompt, cap, "$ ");
    } else {
        snprintf(prompt, cap, "%s$ ", cwd);
    }
}

void redraw_input(const char *prompt, const char *line, size_t length, size_t cursor) {
    write_terminal("\r", 1);
    write_terminal(prompt, strlen(prompt));
    write_terminal(line, length);
    write_terminal("\033[K", 3);

    if (cursor < length) {
        char move_left[32];
        int move_len = snprintf(move_left, sizeof(move_left), "\033[%zuD", length - cursor);
        if (move_len > 0 && (size_t)move_len < sizeof(move_left)) {
            write_terminal(move_left, (size_t)move_len);
        }
    }
}

// Читаем строку в raw mode и обрабатываем основные клавиши редактирования
int read_interactive_line(char *line, size_t cap, int continuation) {
    struct termios original, raw;
    if (tcgetattr(STDIN_FILENO, &original) < 0) {
        perror("mysh: tcgetattr");
        return -1;
    }

    raw = original;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) < 0) {
        perror("mysh: tcsetattr");
        return -1;
    }

    char prompt[4096];
    make_prompt(prompt, sizeof(prompt), continuation);
    write_terminal(prompt, strlen(prompt));

    size_t length = 0;
    size_t cursor = 0;
    int result = 1;
    line[0] = '\0';

    while (1) {
        unsigned char ch;
        ssize_t n = read(STDIN_FILENO, &ch, 1);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            result = -1;
            break;
        }
        if (n == 0 || ch == 4) { // Ctrl-D
            result = length == 0 ? 0 : 1;
            break;
        }
        if (ch == '\r' || ch == '\n') {
            write_terminal("\n", 1);
            break;
        }
        if (ch == 27) { // Escape sequence for cursor movement
            unsigned char sequence[2];
            if (read(STDIN_FILENO, &sequence[0], 1) == 1 && sequence[0] == '[' &&
                read(STDIN_FILENO, &sequence[1], 1) == 1) {
                if (sequence[1] == 'D' && cursor > 0) {
                    --cursor;
                    redraw_input(prompt, line, length, cursor);
                } else if (sequence[1] == 'C' && cursor < length) {
                    ++cursor;
                    redraw_input(prompt, line, length, cursor);
                }
            }
            continue;
        }
        if (ch == 8 || ch == 127) { // Backspace
            if (cursor > 0) {
                memmove(line + cursor - 1, line + cursor, length - cursor + 1);
                --cursor;
                --length;
                redraw_input(prompt, line, length, cursor);
            }
            continue;
        }
        if (ch >= 32 && ch <= 126 && length + 1 < cap) {
            memmove(line + cursor + 1, line + cursor, length - cursor + 1);
            line[cursor++] = (char)ch;
            ++length;
            redraw_input(prompt, line, length, cursor);
        }
    }

    if (result == 0) {
        write_terminal("\n", 1);
    }
    if (tcsetattr(STDIN_FILENO, TCSANOW, &original) < 0) {
        perror("mysh: tcsetattr");
        return -1;
    }
    return result;
}

int read_shell_line(char *line, size_t cap, int continuation) {
    if (!is_interactive) {
        return fgets(line, (int)cap, stdin) == NULL ? 0 : 1;
    }

    int result = read_interactive_line(line, cap, continuation);
    if (result != 1) {
        return result;
    }

    size_t length = strlen(line);
    if (length + 1 >= cap) {
        return -1;
    }
    line[length++] = '\n';
    line[length] = '\0';
    return 1;
}

void init_shell() {
    is_interactive = isatty(STDIN_FILENO);

    if (is_interactive) {
        pid_t shell_pgid = getpid();
        if (setpgid(shell_pgid, shell_pgid) < 0) {
            perror("mysh: couldn't put shell in its own process group");
        }
        
        tcsetpgrp(STDIN_FILENO, shell_pgid);

        signal(SIGINT, SIG_IGN);
        signal(SIGQUIT, SIG_IGN);
        signal(SIGTSTP, SIG_IGN);
        signal(SIGTTIN, SIG_IGN);
        signal(SIGTTOU, SIG_IGN);
    }
}

int continue_line(char *line) {
    int len = strlen(line);
    if (len == 0) {
        return 0;
    }
    int idx = len - 1;
    if (line[idx] == '\n') {
        --idx;
    }
    if (idx < 0) {
        return 0;
    }

    if (line[idx] == '\\') {
        int backslash_counter = 0;
        while (idx >= 0 && line[idx] == '\\') {
            ++backslash_counter;
            --idx;
        }
        return (backslash_counter % 2) != 0;
    }

    return 0;
}

int run_command_line(char *line, int dump_tokens, int dump_ast) {
    char *cmd_line_copy = strdup(line);
    int len = strlen(cmd_line_copy);
    if (len > 0 && cmd_line_copy[len - 1] == '\n') {
        cmd_line_copy[len - 1] = '\0';
    }

    update_jobs();

    if (cmd_line_copy[0] == '\0' || cmd_line_copy[0] == '#') {
        free(cmd_line_copy);
        return 0;
    }

    Lexer lexer = make_lexer(line);
    Tokenlist tokens = tokenize(&lexer);

    if (lexer.has_error || tokens.data == NULL) {
        free(cmd_line_copy);
        return 2;
    }
    
    if (dump_tokens) {
        print_tokens(&tokens);
        free_tokenlist(&tokens);
        free(cmd_line_copy);
        return 0;
    }

    Parser parser = make_parser(&tokens);
    ExprNode *ast = parse(&parser);

    if (parser.has_error || ast == NULL) {
        free_tokenlist(&tokens);
        free(cmd_line_copy);
        return 2;
    }

    if (dump_ast) {
        print_ast(ast, 0);
    }

    if (dump_tokens || dump_ast) {
        free_ast(ast);
        free_tokenlist(&tokens);
        free(cmd_line_copy);
        return 0;
    }

    int status = execute(ast, 0, cmd_line_copy);

    free_tokenlist(&tokens);
    free_ast(ast);
    free(cmd_line_copy);
    return status;
}

int main(int argc, char *argv[]) {
    int dump_tokens = 0;
    int dump_ast = 0;
    char *cmd_to_run = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump-tokens") == 0) {
            dump_tokens = 1;
        } else if (strcmp(argv[i], "--dump-ast") == 0) {
            dump_ast = 1;
        } else if (strcmp(argv[i], "-c") == 0) {
            if (i + 1 < argc) {
                cmd_to_run = argv[i + 1];
                i++;
            } else {
                fprintf(stderr, "mysh: option '-c' requires an argument\n");
                return 1;
            }
        }
    }

    if (cmd_to_run != NULL || dump_tokens || dump_ast) {
        is_interactive = 0;
    } else {
        init_shell();
    }

    if (cmd_to_run != NULL) {
        return run_command_line(cmd_to_run, dump_tokens, dump_ast);
    }

    if (dump_tokens || dump_ast) {
        char full_line[MAX_LINE * 4] = "";
        char buf[MAX_LINE];
        while (fgets(buf, sizeof(buf), stdin) != NULL) {
            strcat(full_line, buf);
        }
        return run_command_line(full_line, dump_tokens, dump_ast);
    }

    char full_line[MAX_LINE * 4];

    while (1) {
        int result = read_shell_line(full_line, sizeof(full_line), 0);
        if (result <= 0) {
            break;
        }

        while (continue_line(full_line)) {
            int flen = strlen(full_line);
            while (flen > 0 && ((full_line[flen - 1] == '\n') || (full_line[flen - 1] == '\\'))) {
                full_line[flen - 1] = '\0';
                --flen;
            }
            char next_buf[MAX_LINE];
            result = read_shell_line(next_buf, sizeof(next_buf), 1);
            if (result <= 0) {
                break;
            }
            size_t used = strlen(full_line);
            size_t next_len = strlen(next_buf);
            if (used + next_len >= sizeof(full_line)) {
                fprintf(stderr, "mysh: command line is too long\n");
                full_line[0] = '\0';
                break;
            }
            memcpy(full_line + used, next_buf, next_len + 1);
        }

        if (full_line[0] != '\0') {
            run_command_line(full_line, 0, 0);
        }
    }
    return 0;
}
