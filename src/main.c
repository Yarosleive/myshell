#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>

#include "lexer.h"
#include "parser.h"
#include "executor.h"
#include "ast.h"
#include "vars.h"
#include "shell.h"

#define MAX_LINE 2048

int shell_last_status = 0;
pid_t shell_process_pid = 0;

int main(int argc, char *argv[]) {
    int dump_tokens = 0;
    int dump_ast = 0;
    char *cmd_to_run = NULL;

    // обработка аргументов
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump-tokens") == 0) {
            dump_tokens = 1;
        } else if (strcmp(argv[i], "--dump-ast") == 0) {
            dump_ast = 1;
        } else if (strcmp(argv[i], "-c") == 0) {
            if (i + 1 < argc) {
                cmd_to_run = argv[i + 1];
                i++;
            } else { // после -с нет аргумента
                fprintf(stderr, "mysh: option '-c' requires an argument\n");
                return 1;
            }
        }
    }

    init_var_table();
    load_env();
    shell_process_pid = getpid(); // запоминаем пид шелла
    // интерактивность
    if (cmd_to_run != NULL || dump_tokens || dump_ast) {
        is_interactive = 0;
    } else {
        init_shell();
    }

    // -с мод
    if (cmd_to_run != NULL) {
        if (dump_tokens || dump_ast) {
            return run_command_line(cmd_to_run, dump_tokens, dump_ast);
        }
        return run_command_text(cmd_to_run);
    }

    // --dump-tokenы, --dump-ast - читаем до еофа
    if (dump_tokens || dump_ast) {
        char full_line[MAX_LINE * 4] = "";
        char buf[MAX_LINE];
        while (fgets(buf, sizeof(buf), stdin) != NULL) {
            strcat(full_line, buf);
        }
        return run_command_line(full_line, dump_tokens, dump_ast);
    }

    return run_shell_loop();
}
