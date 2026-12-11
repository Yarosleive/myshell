#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <errno.h>
#include <ctype.h>

#include "lexer.h"
#include "parser.h"
#include "executor.h"
#include "jobs.h"
#include "ast.h"
#include "builtins.h"

#define MAX_LINE 2048

int is_interactive = 0;
int shell_last_status = 0;
pid_t shell_process_pid = 0;

// вывод сообщения
int write_terminal(const char *text, size_t length) {
    // пытаемся вывести, пока не выведем всё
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

// выводит путь при выводе приглашения
void make_path(char *prompt, size_t cap, int continuation) {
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

// перерисовка строки, которую юзер вводит в данный момент
void redraw_input(const char *prompt, const char *line, size_t length, size_t cursor) {
    write_terminal("\r", 1);
    write_terminal(prompt, strlen(prompt)); // приглашение 
    write_terminal(line, length); // строка
    write_terminal("\033[K", 3); // справа от курсора всё очищаем

    // если курсор не в конце, перемещаем его
    if (cursor < length) {
        char move_left[32];
        int move_len = snprintf(move_left, sizeof(move_left), "\033[%zuD", length - cursor); // D - сдвиг курсора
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
    // убираем канонический режим, чтобы читать не после Enter, а по символу
    // дабы влево-вправо двигать курсор
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    raw.c_cc[VMIN] = 1; // read дожидается хотя бы 1 символа
    raw.c_cc[VTIME] = 0; // таймаут отсутствует
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) < 0) { // устанавливаем настройки
        perror("mysh: tcsetattr");
        return -1;
    }

    char prompt[4096];
    make_path(prompt, sizeof(prompt), continuation);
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
        // 27 - стреки: <- и ->
        if (ch == 27) {
            // Клавиши со стрелками обычно передают не один символ, а последовательность символов.
            unsigned char sequence[2];
            if (read(STDIN_FILENO, &sequence[0], 1) == 1 && sequence[0] == '[' &&
                read(STDIN_FILENO, &sequence[1], 1) == 1) {
                if (sequence[1] == 'D' && cursor > 0) { // ESC [ D - влево
                    --cursor;
                    redraw_input(prompt, line, length, cursor);
                } else if (sequence[1] == 'C' && cursor < length) { // // ESC [ С - вправо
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

// читаем строку, добавляем перенос троки и терминатор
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

// запуск шелла
void init_shell() {
    is_interactive = isatty(STDIN_FILENO);

    if (is_interactive) {
        pid_t shell_pgid = getpid();
        if (setpgid(shell_pgid, shell_pgid) < 0) {
            perror("mysh: couldn't put shell in its own process group");
        }
        
        tcsetpgrp(STDIN_FILENO, shell_pgid);

        set_signals_on_default();
    }
}

// нужно ли продолжать ввод при законченной строке
int continue_line(char *line) {
    size_t len = strlen(line);
    char quote = '\0';
    int paren_depth = 0;
    int last_is_operator = 0;
    char last_operator[4] = "";

    for (size_t i = 0; i < len; ++i) {
        char c = line[i];
        if (quote != '\0') {
            if (quote == '"' && c == '\\' && i + 1 < len) { // содержимое кавычек пропускаем
                ++i;
                continue;
            }
            if (c == quote) {
                quote = '\0';
                last_is_operator = 0;
            }
            continue;
        }
        if (c == '#' && (i == 0 || isspace(line[i - 1]) ||
                         strchr("|&;()<>\n", line[i - 1]) != NULL)) {
            break;
        }
        if (c == '\\') {
            if (i + 1 < len && line[i + 1] == '\n') {
                if (i + 2 == len) {
                    return 1; // обратный слэш в конце строки, ждём след ввод
                }
                ++i;
                continue;
            }
            if (i + 1 == len) {
                return 1;
            }
            ++i;
            last_is_operator = 0;
            continue;
        }
        if (c == '\'' || c == '"') { // запоминаем кавычку
            quote = c;
            last_is_operator = 0;
            continue;
        }
        if (c == '(') {
            ++paren_depth;
            strcpy(last_operator, "(");
            last_is_operator = 1;
            continue;
        }
        if (c == ')') {
            if (paren_depth > 0) {
                --paren_depth;
            }
            last_is_operator = 0;
            continue;
        }
        if (c == '|' || c == '&' || c == '<' || c == '>') {
            size_t op_start = i;
            while (i + 1 < len && (line[i + 1] == '|' || line[i + 1] == '&' ||
                                   line[i + 1] == '<' || line[i + 1] == '>')) {
                ++i;
            }
            size_t op_len = i - op_start + 1;
            if (op_len > sizeof(last_operator) - 1) {
                op_len = sizeof(last_operator) - 1;
            }
            memcpy(last_operator, line + op_start, op_len);
            last_operator[op_len] = '\0';
            last_is_operator = 1;
            continue;
        }
        if (c == ';') {
            strcpy(last_operator, ";");
            last_is_operator = 1;
            continue;
        }
        if (!isspace((unsigned char)c)) {
            last_is_operator = 0;
        }
    }

    if (quote != '\0' || paren_depth > 0) { // не законч строка или скобка не закрытая
        return 1;
    }
    // обработка незаконченного оператора в конце
    if (last_is_operator && // заканчивается ли команд оператором бещ продолжения
        (strcmp(last_operator, "|") == 0 || strcmp(last_operator, "|&") == 0 ||
         strcmp(last_operator, "||") == 0 || strcmp(last_operator, "&&") == 0 ||
         strcmp(last_operator, "<") == 0 || strcmp(last_operator, ">") == 0 ||
         strcmp(last_operator, ">>") == 0 || strcmp(last_operator, "<>") == 0 ||
         strcmp(last_operator, "&>") == 0 || strcmp(last_operator, "&>>") == 0)) {
        return 1;
    }
    return 0;
}

// удаление обратного слэша в конце строки, если есть продолжение у строки
int strip_line_continuation(char *line) {
    // сначала удаляем слэши
    size_t len = strlen(line);
    if (len < 2 || line[len - 1] != '\n') {
        return 0;
    }
    size_t slash_start = len - 1;
    while (slash_start > 0 && line[slash_start - 1] == '\\') {
        --slash_start;
    }
    size_t slash_count = len - 1 - slash_start;
    if (slash_count == 0 || slash_count % 2 == 0) {
        return 0;
    }

    // обработка передней части строки до конечныз слэшей
    char quote = '\0';
    for (size_t i = 0; i < slash_start; ++i) {
        char c = line[i];
        if (quote == '\'') {
            if (c == '\'') {
                quote = '\0';
            }
        } else if (quote == '"') {
            if (c == '\\' && i + 1 < slash_start) { // внутри кавычек игнорим спец символы
                ++i;
            } else if (c == '"') { // запоминаем  кавычку
                quote = '\0';
            }
        } else if (c == '\'' || c == '"') { // запоминаем  кавычку
            quote = c;
        } else if (c == '\\' && i + 1 < slash_start) { // пропускаем специальные символы
            ++i;
        }
    }
    if (quote == '\'') {
        return 0;
    }
    line[len - 2] = '\0';
    return 1;
}

// запуск строки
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
    // лексинг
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

    // парсинг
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

    // выполнение
    int status = execute(ast, 0, cmd_line_copy);

    free_tokenlist(&tokens);
    free_ast(ast);
    free(cmd_line_copy);
    return status;
}

// обработка команд, переданных через -с
int run_command_text(const char *text) {
    char pending[MAX_LINE * 4] = "";
    size_t used = 0;
    const char *cursor = text; // место, которое ещё не обработано

    while (*cursor != '\0') {
        const char *newline = strchr(cursor, '\n'); // ищем конец строки
        size_t part_len = newline == NULL ? strlen(cursor) : (size_t)(newline - cursor) + 1;
        if (used + part_len >= sizeof(pending)) {
            fprintf(stderr, "mysh: command line is too long\n");
            return 2;
        }
        // копируем строку в конец пендинга
        memcpy(pending + used, cursor, part_len);
        used += part_len;
        pending[used] = '\0';
        cursor += part_len;

        while (continue_line(pending)) { // нужно ли продолжать строку
            if (strip_line_continuation(pending)) { // удаляем слэшы
                used = strlen(pending);
            }
            // команда требует продолжения
            if (*cursor == '\0') {
                run_command_line(pending, 0, 0);
                return 2;
            }

            // ищем новую строку
            newline = strchr(cursor, '\n');
            part_len = newline == NULL ? strlen(cursor) : (size_t)(newline - cursor) + 1;
            if (used + part_len >= sizeof(pending)) {
                return 2;
            }

            // добавляем строку в пендинг
            memcpy(pending + used, cursor, part_len);
            used += part_len;
            pending[used] = '\0';
            cursor += part_len;
        }

        // исполняем команду
        int status = run_command_line(pending, 0, 0);
        if (status == 2) {
            return 2;
        }
        shell_last_status = status;
        pending[0] = '\0';
        used = 0;
    }

    // обработка текста без завершающего \n
    if (used != 0) {
        if (continue_line(pending)) {
            run_command_line(pending, 0, 0);
            return 2;
        }
        int status = run_command_line(pending, 0, 0);
        if (status == 2) {
            return 2;
        }
        shell_last_status = status;
    }
    return shell_last_status;
}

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
            } else {
                fprintf(stderr, "mysh: option '-c' requires an argument\n");
                return 1;
            }
        }
    }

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

    // --dump-tokend, --dump-ast - читаем до еофа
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
        int result = read_shell_line(full_line, sizeof(full_line), 0); // читаем строку

        // ввод закончился - закругляемся
        if (result == 0) {
            if (is_interactive) {
                char *exit_args[] = {"exit", NULL};
                if (builtin_exit(exit_args) != 0) {
                    continue;
                }
            }
            return shell_last_status;
        }
        // ошибка
        if (result < 0) {
            return 1;
        }

        // дочитываем продолжение команды
        while (continue_line(full_line)) {
            strip_line_continuation(full_line);
            char next_buf[MAX_LINE];
            result = read_shell_line(next_buf, sizeof(next_buf), 1);

            if (result <= 0) {
                if (!is_interactive) {
                    run_command_line(full_line, 0, 0);
                    return 2;
                }
                fprintf(stderr, "mysh: syntax error: incomplete command\n");
                full_line[0] = '\0';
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

        // выполнение
        if (full_line[0] != '\0') {
            int status = run_command_line(full_line, 0, 0);
            if (status == 2 && !is_interactive) {
                return 2;
            }
            shell_last_status = status;
        }
    }
}
