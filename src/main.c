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
#include "vars.h"
#include "builtins.h"

#define MAX_LINE 2048

int is_interactive = 0;
int shell_last_status = 0;
pid_t shell_process_pid = 0;

// вывод сообщения
// возвращает 0 - всё ок, иначе -1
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

// записываем путь к текущей директории в promt или приглашение продолжить ввод
void make_path(char *prompt, size_t cap, int continuation) {
    // предыдущая строка не завершена
    if (continuation) {
        snprintf(prompt, cap, "> ");
        return;
    }

    // записываем путь к текущей директории в promt
    char cwd[4096];
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        snprintf(prompt, cap, "$ ");
    } else {
        snprintf(prompt, cap, "%s$ ", cwd);
    }
}

/*Перерисовка строки, которую пользователь сейчас вводит
Курсор стоит в конце строки -> стираем то, что справа от курсора(остатки старой строки)
->если надо, двигаем курсор)
заменяем мей флаг ECHO в термиос*/
void redraw_input(const char *prompt, const char *line, size_t length, size_t cursor) {
    write_terminal("\r", 1);
    write_terminal(prompt, strlen(prompt)); // приглашение 
    write_terminal(line, length); // строка
    write_terminal("\033[K", 3); // справа от курсора всё очищаем

    // если курсор не в конце - перемещаем его
    if (cursor < length) {
        char move_left[32];
        int move_len = snprintf(move_left, sizeof(move_left), "\033[%zuD", length - cursor); // D - сдвиг курсора
        if (move_len > 0 && (size_t)move_len < sizeof(move_left)) {
            write_terminal(move_left, (size_t)move_len);
        }
    }
}

// Читаем строку в raw mode и обрабатываем основные клавиши редактирования
// возвращает 0 при ^D, 1, если при ^D строка не пуста или в конце строки стоит перенос
// -1 при ошибке
int read_interactive_line(char *line, size_t cap, int continuation) {
    struct termios original, raw;
    if (tcgetattr(STDIN_FILENO, &original) < 0) { // записываем текущие настройки терминала
        perror("mysh: tcgetattr");
        return -1;
    }

    raw = original;
    // убираем ICANON - посимвольный вход и ЭХО
    // вместо ЭХО redraw_input
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    raw.c_cc[VMIN] = 1; // read дожидается хотя бы 1 символа
    raw.c_cc[VTIME] = 0; // таймаут отсутствует
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) < 0) { // устанавливаем настройки терминала
    // TCSANOW - сразу же
        perror("mysh: tcsetattr");
        return -1;
    }

    char prompt[4096]; // наша строка ввода
    make_path(prompt, sizeof(prompt), continuation);
    write_terminal(prompt, strlen(prompt));

    size_t length = 0;
    size_t cursor = 0;
    int result = 1;
    line[0] = '\0';

    while (1) {
        unsigned char ch;
        ssize_t n = read(STDIN_FILENO, &ch, 1); // берём 1 байт
        if (n < 0) {
            if (errno == EINTR) { // при прерывании продолжаем
                continue;
            }
            result = -1;
            break;
        }
        if (n == 0 || ch == 4) { // Ctrl-D
            result = length == 0 ? 0 : 1;
            break;
        }
        if (ch == '\r' || ch == '\n') { // перенос строки
            write_terminal("\n", 1);
            break;
        }
        // Код 27 - стреки: <- и ->
        if (ch == 27) {
            // Клавиши со стрелками обычно передают не один символ, а последовательность символов.
            unsigned char sequence[2]; // читаем 2 следующих символа
            if (read(STDIN_FILENO, &sequence[0], 1) == 1 && sequence[0] == '[' &&
                read(STDIN_FILENO, &sequence[1], 1) == 1) {
                if (sequence[1] == 'D' && cursor > 0) { // ESC [ D - курсор влево
                    --cursor;
                    redraw_input(prompt, line, length, cursor); // перерисовка текущей строки ввода
                } else if (sequence[1] == 'C' && cursor < length) { // ESC [ С - курсор вправо
                    ++cursor;
                    redraw_input(prompt, line, length, cursor);
                }
            }
            continue;
        }
        if (ch == 8 || ch == 127) { // Backspace
            if (cursor > 0) { // сдвигаем остаток строки на 1 символ
                // перемещаем в (line + cursor - 1)
                // (length - cursor + 1) байт начиная с (line + cursor)
                memmove(line + cursor - 1, line + cursor, length - cursor + 1);
                --cursor; // смещается позиция курсора
                --length; // длина строки уменьшается
                redraw_input(prompt, line, length, cursor);
            }
            continue;
        }
        if (ch >= 32 && ch <= 126 && length + 1 < cap) { // обычный печатный символ вставляем
            // перемещаем в (line + cursor + 1)
            // (length - cursor) байт начиная с (line - cursor + 1)
            memmove(line + cursor + 1, line + cursor, length - cursor + 1);
            line[cursor++] = (char)ch; // добавляем введённый символ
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
    // если result равен 1, значит в строке что-то набрано
    // result == 0 - пустная строка
    return result;
}

// читаем строку, добавляем перенос троки и терминатор
// в интерактивном режиме возвращает -1 при ошибке, 0 - строка закончилась на ^D, 1 - \n, ^D
// в неинтерактивном режиме 0 - конец строки или ошибка, 1 - успешное чтение
int read_shell_line(char *line, size_t cap, int continuation) {
    // в неинтерактивном режиме просто читаем строку
    if (!is_interactive) {
        return fgets(line, (int)cap, stdin) == NULL ? 0 : 1;
    }

    // интерактивно читаем строку
    int result = read_interactive_line(line, cap, continuation);
    if (result != 1) { // пустая строка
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

    // шелл должен быть в своей группе и владеть терминалом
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

// нужно ли продолжать ввод при законченной строке: возвращает 0 - нет, 1 - да
// Считает открытые группы только в позиции команды.
static int open_group_depth(const char *line) {
    int depth = 0;
    int command_start = 1;
    for (int i = 0; line[i] != '\0'; ) {
        char c = line[i];
        if (c == '\n') {
            command_start = 1;
            ++i;
            continue;
        }
        if (isspace((unsigned char)c)) {
            ++i;
            continue;
        }
        if (c == '#') {
            while (line[i] && line[i] != '\n') {
                ++i;
            }
            continue;
        }
        if (strchr("|&;()<>", c)) {
            command_start = strchr("|&;(", c) != NULL;
            ++i;
            continue;
        }
        int start = i;
        while (line[i] && !isspace((unsigned char)line[i]) && !strchr("|&;()<>", line[i])) {
            if (line[i] == '\\' && line[i + 1]) {
                i += 2;
            } else if (line[i] == '\'' || line[i] == '"') {
                char quote = line[i++];
                while (line[i] && line[i] != quote) {
                    if (quote == '"' && line[i] == '\\' && line[i + 1]) {
                        ++i;
                    }
                    ++i;
                }
                if (line[i]) {
                    ++i;
                }
            } else {
                ++i;
            }
        }
        if (command_start && i - start == 1) {
            if (line[start] == '{') {
                ++depth;
                continue;
            }
            if (line[start] == '}' && depth > 0) {
                --depth;
            }
            if (line[start] == '!') {
                continue;
            }
        }
        command_start = 0;
    }
    return depth;
}

int continue_line(char *line) {
    size_t len = strlen(line);
    char quote = '\0'; // кавычка
    int paren_depth = 0; // глубина скобок
    int last_is_operator = 0; // в конце стоит оператор
    char last_operator[4] = ""; // какой оператор в конце

    for (size_t i = 0; i < len; ++i) {
        char c = line[i];
        if (quote != '\0') { // внутри кавычек
            if (quote == '"' && c == '\\' && i + 1 < len) { // экранированный символ в кавычках пропускаем
                ++i;
                continue;
            }
            if (c == quote) { // кавычка закончилась
                quote = '\0';
                last_is_operator = 0;
            }
            continue;
        }
        // '#' в самом начале или после пробела/одного из символов
        if (c == '#' && (i == 0 || isspace(line[i - 1]) || strchr("|&;()<>\n", line[i - 1]) != NULL)) {
            while (i < len && line[i] != '\n') {
                ++i;
            }
            if (i == len) {
                break;
            }
            last_is_operator = 0;
            continue;
        }
        if (c == '\\') { // обратный слэш вне кавычек
            if (i + 1 < len && line[i + 1] == '\n') { // экранируем перенос строки
                if (i + 2 == len) {
                    return 1; // обратный слэш в конце строки, ждём след ввод
                }
                // пропускаем \n
                ++i;
                continue;
            }
            if (i + 1 == len) { // в конце строки - надо продолжить
                return 1;
            }
            ++i; // экранируется обычный символ - пропускаем
            last_is_operator = 0;
            continue;
        }
        if (c == '\'' || c == '"') { // запоминаем кавычку
            quote = c;
            last_is_operator = 0;
            continue;
        }
        if (c == '(') { // увеличиваем глубину и запоминаем скобку
            ++paren_depth;
            strcpy(last_operator, "(");
            last_is_operator = 1;
            continue;
        }
        if (c == ')') { // уменьшаем глубину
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
            // записываем оператор
            memcpy(last_operator, line + op_start, op_len);
            last_operator[op_len] = '\0';
            last_is_operator = 1;
            continue;
        }
        if (c == ';') { // запоминает оператор ;
            strcpy(last_operator, ";");
            last_is_operator = 1;
            continue;
        }
        // пробелы пропускаем
        if (!isspace(c)) { // любой другой символ сбрасывает флаг оператора
            last_is_operator = 0;
        }
    }

    if (quote != '\0' || paren_depth > 0 || open_group_depth(line) > 0) { // не закончена строка в кавычках или скобка не закрыта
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
    return 0; // строка не требует продолжения
}

// удаление \n в конце строки, если есть продолжение у строки
// нужна для склейки строк
// возвращает 1 - строка изменена, 0 - не изменена
int strip_line_continuation(char *line) {
    
    size_t len = strlen(line);
    if (len < 2 || line[len - 1] != '\n') {
        return 0;
    }
    // сначала считаем слэши
    size_t slash_start = len - 1;
    while (slash_start > 0 && line[slash_start - 1] == '\\') {
        --slash_start;
    }
    size_t slash_count = len - 1 - slash_start;
    if (slash_count == 0 || slash_count % 2 == 0) { // чётное количество слэшей
        return 0;
    }

    // обработка передней части строки до конечныз слэшей
    char quote = '\0';
    for (size_t i = 0; i < slash_start; ++i) {
        char c = line[i];
        if (quote == '\'') { // внутри одинарных кавычек / - простой символ
            if (c == '\'') {
                quote = '\0';
            }
            continue;
        } else if (quote == '"') {
            if (c == '\\' && i + 1 < slash_start) {
                // внутри двойных кавычек / экранирует следующий символ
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
    if (quote == '\'') { // мы остались внутри кавычек, / - простой символ
        return 0; 
    }
    line[len - 2] = '\0'; // заменяем \ на \0
    return 1;
}

// запуск строки
// возвращает 0 - всё ок, 2 - ошибка лексера или парсера, status - код возврата
int run_command_line(char *line, int dump_tokens, int dump_ast) {
    // копируем cтроку и убирае перенос строки
    char *cmd_line_copy = strdup(line);
    int len = strlen(cmd_line_copy);
    if (len > 0 && cmd_line_copy[len - 1] == '\n') {
        cmd_line_copy[len - 1] = '\0';
    }

    // пустая строка или сразу идет комментарий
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
        return parser.has_error ? 2 : 0;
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
// возвращает 2 по ошибке, иначе - shell_last_status
int run_command_text(const char *text) {
    char buf[MAX_LINE * 4] = "";
    size_t used = 0; // текущая длина строки
    const char *cursor = text; // указатель на непрочитанную часть текста

    while (*cursor != '\0') {
        const char *newline = strchr(cursor, '\n'); // ищем конец строки
        size_t part_len = newline == NULL ? strlen(cursor) : (size_t)(newline - cursor) + 1;
        if (used + part_len >= sizeof(buf)) { // проверяем переполнение буфера
            fprintf(stderr, "mysh: command line is too long\n");
            return 2;
        }
        // копируем строку в конец пендинга
        memcpy(buf + used, cursor, part_len);
        used += part_len;
        buf[used] = '\0';
        cursor += part_len;

        while (continue_line(buf)) { // дочитывание строки
            if (strip_line_continuation(buf)) { // убираем экранируемый перенос строки
                used = strlen(buf); // пересчитываем длину
            }
            
            if (*cursor == '\0') {
                run_command_line(buf, 0, 0);
                return 2;
            }

            // дописываем следующую строку в буфер
            newline = strchr(cursor, '\n');
            part_len = newline == NULL ? strlen(cursor) : (size_t)(newline - cursor) + 1;
            if (used + part_len >= sizeof(buf)) { // проверяем переполнение буфера
                return 2;
            }

            // добавляем строку в буфер
            memcpy(buf + used, cursor, part_len);
            used += part_len;
            buf[used] = '\0';
            cursor += part_len;
        }

        // исполняем команду
        int status = run_command_line(buf, 0, 0);
        if (status == 2) {
            return 2;
        }
        shell_last_status = status;
        //
        buf[0] = '\0';
        used = 0;
    }

    // обработка текста без завершающего \n
    if (used != 0) {
        if (continue_line(buf)) {
            run_command_line(buf, 0, 0);
            return 2;
        }
        int status = run_command_line(buf, 0, 0);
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

    char full_line[MAX_LINE * 4];

    // основной цикл
    while (1) {
        update_jobs();
        int result = read_shell_line(full_line, sizeof(full_line), 0); // читаем строку

        // выход по ^D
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
            // читаем следующую строку
            result = read_shell_line(next_buf, sizeof(next_buf), 1);

            if (result <= 0) {
                // в неинтерактивном режиме при незавершенной команде обрабатываем строку и завершаемся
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
            // лепим новую строку в основной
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
