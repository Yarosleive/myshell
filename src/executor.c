#include "executor.h"
#include "builtins.h"
#include "jobs.h"
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <signal.h>
#include <errno.h>

Jobs job_table = {NULL, NULL, 0};
int next_job_id = 1;
Job *current_job = NULL;
Job *previous_job = NULL;
extern int is_interactive;
extern int shell_last_status;
DisownedProc *disowned_procs = NULL;

// Является ли функция встроенной
int is_builtin(char *name) {
    return (strcmp("echo", name) == 0 || strcmp("cd", name) == 0 || strcmp("pwd", name) == 0 ||
            strcmp("help", name) == 0 || strcmp("exit", name) == 0 || strcmp("jobs", name) == 0 ||
            strcmp("fg", name) == 0 || strcmp("bg", name) == 0 || strcmp("kill", name) == 0 ||
            strcmp("wait", name) == 0 || strcmp("umask", name) == 0 || strcmp("disown", name) == 0 ||
            strcmp("exec", name) == 0) ||  strcmp("set", name) == 0 || strcmp("unset", name) == 0 ||
            strcmp("export", name) == 0;
}

// Игнорируем сигналы
void set_signals_on_default(void) {
    signal(SIGINT, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
}

int take_terminal_control(pid_t pgid) {
    if (!isatty(STDIN_FILENO)) {
        return 0;
    }

    struct sigaction old_action;
    struct sigaction ignore_action = {0};
    ignore_action.sa_handler = SIG_IGN;
    sigemptyset(&ignore_action.sa_mask);
    if (sigaction(SIGTTOU, &ignore_action, &old_action) < 0) {
        return 0;
    }

    int result = tcsetpgrp(STDIN_FILENO, pgid) == 0;
    sigaction(SIGTTOU, &old_action, NULL);
    return result;
}

// Игнорим SIGTTOU, передаем терминал, возвращаем
void child_take_terminal_control(pid_t pgid, int has_tty) {
    if (!has_tty) {
        return;
    }
    
    if (signal(SIGTTOU, SIG_IGN) == 0) {
        tcsetpgrp(STDIN_FILENO, pgid);
        signal(SIGTTOU, SIG_DFL);
    }
}

void restore_terminal_control(int had_control) {
    if (!had_control) {
        return;
    }

    struct sigaction old_action;
    struct sigaction ignore_action = {0};
    ignore_action.sa_handler = SIG_IGN;
    sigemptyset(&ignore_action.sa_mask);
    if (sigaction(SIGTTOU, &ignore_action, &old_action) == 0) {
        tcsetpgrp(STDIN_FILENO, getpgrp());
        sigaction(SIGTTOU, &old_action, NULL);
    }
}

/*Обработка перенаправлений. Проходится по списку перенаправлений,
открывает файлы с нужными флагами, перенапрвлет ввод/вывод и закрывает файл*/
int apply_redirections(ExprNode *redirs) {
    ExprNode *cur = redirs;
    while (cur != NULL) {
        if (cur->type != NODE_REDIR) {
            break;
        }

        int target_fd;
        int flags = 0;
        if (cur->redir.op == REDIR_LESS) {
            target_fd = STDIN_FILENO;
            flags = O_RDONLY;
        } else if (cur->redir.op == REDIR_GREATER) {
            target_fd = STDOUT_FILENO;
            flags = O_WRONLY | O_CREAT | O_TRUNC;
        } else if (cur->redir.op == REDIR_GG){ // GG
            target_fd = STDOUT_FILENO;
            flags = O_WRONLY | O_CREAT | O_APPEND;
        } else if (cur->redir.op == REDIR_AMPERSAND_GREATER){ // &>
            target_fd = STDERR_FILENO; //
            flags = O_WRONLY | O_CREAT | O_TRUNC;
        } else if (cur->redir.op == REDIR_AMPERSAND_GG){ // &>>
            target_fd = STDERR_FILENO; // &>>
            flags = O_WRONLY | O_CREAT | O_APPEND;
        } else { // <>
            target_fd = STDIN_FILENO;
            flags = O_RDWR | O_CREAT;
        }
        int fd = open(cur->redir.fname, flags, 0666);

        if (fd < 0) {
            fprintf(stderr, "mysh: %s: %s\n", cur->redir.fname, strerror(errno));
            return 1;
        }

        if (cur->redir.op == REDIR_AMPERSAND_GREATER || cur->redir.op == REDIR_AMPERSAND_GG) {
            if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) {
                fprintf(stderr, "mysh: dup2: %s\n", "dup2");
                close(fd);
                return -1;
            }
        } else if (cur->redir.op == REDIR_LESS_GREATER) {
            if (dup2(fd, STDIN_FILENO) < 0 || dup2(fd, STDOUT_FILENO) < 0) {
                fprintf(stderr, "mysh: dup2: %s\n", "dup2");
                close(fd);
                return -1;
            }
        } else {
            if (dup2(fd, target_fd) < 0) {
                fprintf(stderr, "mysh: dup2: %s\n", "dup2");
                close(fd);
                return -1;
            }
        }
        close(fd);
        cur = cur->redir.next;
    }
    return 0;
}

// по сути основная функция
int execute(ExprNode *node, int bg, char *cmd_line) {
    if (node == NULL) {
        return 0;
    }
    switch (node->type) {
        case NODE_LIST:
            return execute_list(node, bg, cmd_line);
        case NODE_AND_OR:
            return execute_and_or(node, bg, cmd_line);
        case NODE_PIPELINE:
            return execute_pipeline(node, bg, cmd_line);
        case NODE_SIMPLE:
            return execute_simple(node, bg, cmd_line);
        case NODE_SUBSHELL:
            return execute_subshell(node, bg, cmd_line);
        default:
            fprintf(stderr, "Executor: unknown ExprNode type\n");
            return 1;
    }
}
/* обработка list. Здесь определяется режим(bg или fg)
Все execute работа/т по общему принципу: исполяем левое поддерево,
и, если есть, правое*/
int execute_list(ExprNode *node, int bg, char *cmd_line) {
    if (node == NULL) {
        return 0;
    }

    int bg2 = node->binary.op == OP_AMPERSAND;
    int left_status = execute(node->binary.left, bg2 || bg, cmd_line);
    shell_last_status = left_status;

    int status = 0;
    if (node->binary.right != NULL) {
        status = execute(node->binary.right, bg, cmd_line);
    }
    return status;
}

int execute_and_or(ExprNode *node, int bg, char *cmd_line) {
    if (node == NULL || node->binary.left == NULL || node->binary.right == NULL) {
        return 0;
    }
    int status = execute(node->binary.left, bg, cmd_line);
    shell_last_status = status;

    if (node->binary.op == OP_AND_IF) {
        if (status == 0) {
            status = execute(node->binary.right, bg, cmd_line);
        }
        return status;
    }
    if (status != 0) {
        status = execute(node->binary.right, bg, cmd_line);
    }
    return status;
}

// Собираем все ноды пайплайна в динамические массивы.
int append_pipeline_command(ExprNode ***cmds, int **pipe_stderr, int *count, int *capacity, ExprNode *command) {
    if (*count == *capacity) {
        // обновляем емкость
        int new_capacity = *capacity == 0 ? 8 : *capacity * 2;
        ExprNode **new_cmds = realloc(*cmds, sizeof(**cmds) * new_capacity);
        if (new_cmds == NULL) {
            return -1;
        }
        int *new_pipe_stderr = realloc(*pipe_stderr, sizeof(**pipe_stderr) * (size_t)new_capacity);
        if (new_pipe_stderr == NULL) {
            return -1;
        }
        *cmds = new_cmds;
        *pipe_stderr = new_pipe_stderr;
        //  в пайп_ерр все новые значения должны быть 0
        for (int i = *capacity; i < new_capacity; ++i) {
            (*pipe_stderr)[i] = 0;
        }
        *capacity = new_capacity;
    }
    (*cmds)[(*count)++] = command;
    return 0;
}

// сборка команд пайплайнов
// передаем двойные указатели, так как фукнция рекурсивна
int collect_pipeline(ExprNode *node, ExprNode ***cmds, int **pipe_stderr, int *count, int *capacity) {
    if (node == NULL) {
        return 0;
    }

    // если у текущего узла типп пайплайн, делаем рекурсию
    if (node->type == NODE_PIPELINE && (node->binary.op == OP_PIPE || node->binary.op == OP_PIPE_ERR)) {
        if (collect_pipeline(node->binary.left, cmds, pipe_stderr, count, capacity) != 0) {
            return -1;
        }
        if (*count == 0) {
            return -1;
        }
        (*pipe_stderr)[*count - 1] = node->binary.op == OP_PIPE_ERR;
        return collect_pipeline(node->binary.right, cmds, pipe_stderr, count, capacity);
    }
    // если тип не пайплайн, добавляем команду вв список cmds
    return append_pipeline_command(cmds, pipe_stderr, count, capacity, node);
}

// завершаем пайплайн
void terminate_pipeline(pid_t *pids, int count) {
    for (int i = 0; i < count; ++i) {
        kill(pids[i], SIGTERM);
    }
    for (int i = 0; i < count; ++i) {
        while (waitpid(pids[i], NULL, 0) < 0 && errno == EINTR) {
        }
    }
}

/*Функция вышла огромная, но по-другому не вышло.
Сначала записываем все ноды в список, создаем (n-1) пайпов.
Дальше с помощью пайпов перенаправляем ввод-вывод у нодов пайплайна
и задаем всем общий pgid,
в самом начале устанавливаем пид группы(пид родителя в i == 0)
Внутренние Node_Simple и Node_Shell приходится обрабатывать
прям здесь, так как специальные функции вызывают форк, который ломает pgid и перенапрвление,
а придумывать что-то оригинально очень лень.
Затем, добавляем группу в таблицу заданий и, если процесс фоновый, завершаемся.
Иначе передавем управление терминалов, ждем заверщения дочерних процессов и 
возвращаем терминал, обрабатывая EXITSTATUS*/
int execute_pipeline(ExprNode *node, int bg, char *cmd_line) {
    if (node == NULL) {
        return 0;
    }

    ExprNode **cmds = NULL;
    int *pipe_stderr = NULL; // какая команда соответствует |&
    int count = 0; // кол-во команд в пайплайне
    int capacity = 0;

    if (collect_pipeline(node, &cmds, &pipe_stderr, &count, &capacity) != 0) {
        fprintf(stderr, "mysh: unable to allocate pipeline\n");
        free(cmds);
        free(pipe_stderr);
        return 1;
    }

    if (count == 0) {
        free(cmds);
        free(pipe_stderr);
        return 0;
    }

    if (count == 1) {
        ExprNode *command = cmds[0];
        if (!bg && command != NULL && command->type == NODE_SIMPLE &&
            command->simple.args != NULL && command->simple.args[0] != NULL &&
            is_builtin(command->simple.args[0])) {
            int status = execute(command, bg, cmd_line);
            free(cmds);
            free(pipe_stderr);
            return status;
        }
    }

    pid_t *pids = malloc(sizeof(*pids) * count);
    ProcState *proc_states = malloc(sizeof(*proc_states) * count);
    if (pids == NULL || proc_states == NULL) {
        fprintf(stderr, "mysh: unable to allocate pipeline\n");
        free(pids);
        free(proc_states);
        free(cmds);
        free(pipe_stderr);
        return 1;
    }

    int has_tty = is_interactive && isatty(STDIN_FILENO) && tcgetpgrp(STDIN_FILENO) == getpgrp();
    int previous_read = -1; // предудыщий канал пайпа
    int started = 0; // на каком мы ребенке
    pid_t pgid = 0;
    /* на каждой итерации циела перенаправляем вывод в текуший пишуший канал пайпа,
    ввод в читающий коней предыдущего пайпа и запоминаем читающий конец текущего пайпа*/
    for (int i = 0; i < count; ++i) {
        int current_pipe[2] = {-1, -1};
        // неудача pipe
        if (i + 1 < count && pipe(current_pipe) < 0) {
            perror("mysh: pipe");
            if (previous_read >= 0) {
                close(previous_read);
            }
            terminate_pipeline(pids, started);
            free(pids);
            free(proc_states);
            free(cmds);
            free(pipe_stderr);
            return 1;
        }

        fflush(NULL); // очищаем буферы перед форком
        pid_t pid = fork();
        if (pid < 0) {
            perror("mysh: fork");
            if (previous_read >= 0) {
                close(previous_read);
            }
            if (current_pipe[0] >= 0) {
                close(current_pipe[0]);
            }
            if (current_pipe[1] >= 0) {
                close(current_pipe[1]);
            }
            terminate_pipeline(pids, started);
            free(pids);
            free(proc_states);
            free(cmds);
            free(pipe_stderr);
            return 1;
        } else if (pid == 0) {
            /*В интерактивном режиме пгидом становится пид 1-й команды
            в неинтерактивном - пид шелла*/
            if (is_interactive) {
                if (i == 0) {
                    pgid = getpid();
                }
                setpgid(0, pgid);
            } else {
                pgid = getpgrp();
            }

            set_signals_on_default();
            // передаём управление терминалом
            if (!bg) {
                child_take_terminal_control(pgid, has_tty);
            }
            
            // перенаправляем поток чтения на читающий канал
            // предыдущего пайпа
            if (previous_read >= 0 && dup2(previous_read, STDIN_FILENO) < 0) {
                perror("mysh: dup2");
                exit(1);
            }
            // перенаправляем вывод в пишуший канал текущего пайпа
            if (current_pipe[1] >= 0 && dup2(current_pipe[1], STDOUT_FILENO) < 0) {
                perror("mysh: dup2");
                exit(1);
            }

            // закрываем читающий канал пред пайпа
            if (previous_read >= 0) {
                close(previous_read);
            }
            // закрываем читающий и пишущий канал текущего пайпа
            if (current_pipe[0] >= 0) {
                close(current_pipe[0]);
            }
            if (current_pipe[1] >= 0) {
                close(current_pipe[1]);
            }
            // вытаскиваем текущую команду
            ExprNode *command = cmds[i];
            if (command == NULL) {
                exit(0);
            }
            // перенаправления либо симпл, либо сабшелл
            ExprNode *redirs = command->type == NODE_SIMPLE ? command->simple.redirs : command->subshell.redirs;
            if (apply_redirections(redirs) != 0) {
                exit(1);
            }
            // перенаправляем ошибки туда же, куда перенаправили ввод
            if (i + 1 < count && pipe_stderr[i] && dup2(STDOUT_FILENO, STDERR_FILENO) < 0) {
                perror("mysh: dup2");
                exit(1);
            }

            // выполняем простую команду без форка, так как форк уже сделан
            if (command->type == NODE_SIMPLE) {
                char **args = command->simple.args;
                int builtin_status = execute_builtin(args);
                if (builtin_status != -1) {
                    exit(builtin_status);
                }

                execvp(args[0], args);
                int exec_status = errno == ENOENT ? 127 : 126;
                fprintf(stderr, "mysh: %s: %s\n", args[0], strerror(errno));
                exit(exec_status);
            }
            if (command->type == NODE_SUBSHELL) {
                int status = execute(command->subshell.inner, 0, cmd_line);
                exit(status);
            }

            fprintf(stderr, "mysh: unexpected node type %d in pipeline\n", command->type);
            exit(1);
        }

        // в интерактивном режие пид группы это пид первого ребёнка, иначе шелл
        if (i == 0) {
            pgid = is_interactive ? pid : getpgrp();
        }
        if (is_interactive) {
            setpgid(pid, pgid);
        }
        pids[started++] = pid;

        if (previous_read >= 0) {
            close(previous_read);
        }
        if (current_pipe[1] >= 0) {
            close(current_pipe[1]);
        }
        previous_read = current_pipe[0];
    }
    
    if (previous_read >= 0) {
        close(previous_read);
    }

    if (bg) {
        int job_id = add_job(pgid, cmd_line, pids, count);
        printf("[%d] %d\n", job_id, (int)pids[count - 1]);
        free(pids);
        free(proc_states);
        free(cmds);
        free(pipe_stderr);
        return 0;
    }

    if (has_tty) {
        take_terminal_control(pgid);
    }

    int last_status = 0;
    int stopped = 0;
    int stopped_status = 128 + SIGTSTP; // нужен, если какой-то процесс остановился
    for (int i = 0; i < count; ++i) {
        int status = 0;
        pid_t waited;
        do {
            waited = waitpid(pids[i], &status, WUNTRACED);
        } while (waited < 0 && errno == EINTR);

        // ECHILD - процесс уже завершился
        if (waited < 0) {
            if (errno != ECHILD) {
                perror("mysh: waitpid");
            }
            proc_states[i] = PROC_DONE;
            continue;
        }

        if (WIFSTOPPED(status)) {
            proc_states[i] = PROC_STOPPED;
            stopped = 1;
            stopped_status = 128 + WSTOPSIG(status);
        } else {
            proc_states[i] = PROC_DONE;
            if (i == count - 1) {
                if (WIFEXITED(status)) {
                    last_status = WEXITSTATUS(status);
                } else if (WIFSIGNALED(status)) {
                    last_status = 128 + WTERMSIG(status);
                } else {
                    last_status = 1;
                }
            }
        }
    }

    restore_terminal_control(has_tty);
    // если пайплайн остановлен - добавляем его в таблицу jobs
    if (stopped) {
        record_stopped_job(pgid, cmd_line, pids, count, proc_states);
        last_status = stopped_status;
    }

    free(pids);
    free(proc_states);
    free(cmds);
    free(pipe_stderr);
    return last_status;
}

/*Выполняем простую команду. Очередной монстр.
Сначала случай fg и встроенной функции, ее просто выполняем с учётом перенаправлений
и всё. Иначе делаем форк, так как без него exec завершит шелл, в нём уставнавливаем pgid.
Дальше то же, что и во второй част pipeline: если bg, то return, иначе
передаём терминал, дожидаемся заверщения дочернего процессаи проверяем EXITSTATUS*/
int execute_simple(ExprNode *node, int bg, char *cmd_line) {
    if (node == NULL || node->simple.args == NULL || node->simple.args[0] == NULL) {
        return 0;
    }
    char **args = node->simple.args;

    // вызываем раньше других встроенных, потому что exec заменяет процесс другой программой
    // не должны исправляться перенаправления, в остальных встроенных они исправляются
    if (bg == 0 && strcmp(args[0], "exec") == 0) {
        if (apply_redirections(node->simple.redirs) != 0) {
            return 1;
        }
        if (args[1] == NULL) {
            return builtin_exec(args);
        }
        int status = builtin_exec(args);
        if (is_interactive) {
            return status;
        }
        exit(status);
    }

    // вызываются раньше и не в форке, так как могут менять состояние самого шелла, пример cd, umask
    if (bg == 0 && is_builtin(args[0])) {
        int saved_stdout = dup(STDOUT_FILENO);
        int saved_stdin = dup(STDIN_FILENO);
        int saved_stderr = dup(STDERR_FILENO);
        if (saved_stdout < 0 || saved_stdin < 0 || saved_stderr < 0) {
            perror("mysh: dup");
            if (saved_stdout >= 0) {
                close(saved_stdout);
            }
            if (saved_stdin >= 0) {
                close(saved_stdin);
            }
            if (saved_stderr >= 0) {
                close(saved_stderr);
            }
            return 1;
        }

        if (apply_redirections(node->simple.redirs) != 0) {
            dup2(saved_stdout, STDOUT_FILENO);
            dup2(saved_stdin, STDIN_FILENO);
            dup2(saved_stderr, STDERR_FILENO);
            close(saved_stdout);
            close(saved_stdin);
            close(saved_stderr);
            return 1;
        }

        int status = execute_builtin(args);

        // сбрасываем буферы, чтоб гарантировать, что текст записался полностью
        // иначе в буферее может остаться текст, который потом выведется в шелле
        fflush(stdout);
        fflush(stderr);
        // возвращаем перенаправления
        dup2(saved_stdout, STDOUT_FILENO);
        dup2(saved_stdin, STDIN_FILENO);
        dup2(saved_stderr, STDERR_FILENO);
        close(saved_stdout);
        close(saved_stdin);
        close(saved_stderr);

        return status;
    }
    
    int has_tty = is_interactive && isatty(STDIN_FILENO) && (tcgetpgrp(STDIN_FILENO) == getpgrp());

    fflush(NULL); // очистка всех буферов, чтобы данные не оказались в обоих процессах
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "execute_simple: fork\n");
        exit(1);
    } else if (pid == 0) {
        // в интерактивном режиме создаем для процесса собственную группу
        if (is_interactive) {
            setpgid(0, 0);
        }

        set_signals_on_default();
        
        // в неинтерактивном режиме передаём терминал
        if (!bg) {
            child_take_terminal_control(getpgrp(), has_tty);
        }
        /*Сначала передаём терминал, чтобы tcsetpgrp не выдавал
        ENOTTY из-за того, что SDTIN_FILENO указывает на вывод терминала*/
        if (apply_redirections(node->simple.redirs) != 0) {
            exit(1);
        }
        // проверяем, является ли функция встроенной
        if (bg) {
            int builtin_status = execute_builtin(args);
            if (builtin_status != -1) {
                exit(builtin_status);
            }
        }

        execvp(args[0], args);
        int exec_status = errno == ENOENT ? 127 : 126;
        fprintf(stderr, "mysh: %s: %s\n", args[0], strerror(errno));
        exit(exec_status);
    }

    // перемещаем дочерний процесс в собственную группу(исключаем гонку)
    if (is_interactive) {
        setpgid(pid, pid);
    }
    
    if (bg) {
        /*Если терминал запущен в интерактивном режиме, задаём пгидом пид ребёнка
        иначе пид шелла*/
        pid_t pgid = is_interactive ? pid : getpgrp();
        int job_id = add_job(pgid, cmd_line, &pid, 1);
        printf("[%d] %d\n", job_id, (int)pid);
        return 0;
    }

    // в шелле тоже передаём управление терминалом дочернему процессу
    if (has_tty) {
        take_terminal_control(pid);
    }

    // ждём завершения дочернего процесса, игнорируем 
    int status = 0;
    pid_t w;
    do {
        w = waitpid(pid, &status, WUNTRACED);
    } while (w < 0 && errno == EINTR); // при прерывании waitpid продолжаем

    // возвращаем терминал шеллу
    restore_terminal_control(has_tty);

    if (w < 0) {
        perror("waitpid");
        return 1;
    }

    // остановленный процесс добавляем в таблицу
    if (WIFSTOPPED(status)) {
        ProcState st = PROC_STOPPED;
        record_stopped_job(pid, cmd_line, &pid, 1, &st);
        return 128 + WSTOPSIG(status);
    }

    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}

/* В сабшелл делаем форк, устанавливаем свою группу процессов и вызываем execute
Потом всё типично*/
int execute_subshell(ExprNode *node, int bg, char *cmd_line) {
    if (node->subshell.inner == NULL) {
        return 0;
    }

    int has_tty = is_interactive && isatty(STDIN_FILENO) && (tcgetpgrp(STDIN_FILENO) == getpgrp());

    fflush(NULL); // очещаем все буферы
    pid_t pid = fork();
    if (pid < 0) {
        perror("pid");
        exit(1);
    } else if (pid == 0) {
        // задаём пгид пидом ребёнка
        if (is_interactive) {
            setpgid(0, 0);
        }

        set_signals_on_default();

        if (!bg) {
            child_take_terminal_control(getpgrp(), has_tty);
        }

        if (apply_redirections(node->subshell.redirs) != 0) {
            exit(1);
        }

        ExprNode *inner = node->subshell.inner;
        if (inner->type == NODE_SIMPLE && inner->simple.args != NULL &&
            inner->simple.args[0] != NULL && !is_builtin(inner->simple.args[0])) {
            if (apply_redirections(inner->simple.redirs) != 0) {
                exit(1);
            }
            execvp(inner->simple.args[0], inner->simple.args);
            int exec_status = errno == ENOENT ? 127 : 126;
            fprintf(stderr, "mysh: %s: %s\n", inner->simple.args[0], strerror(errno));
            exit(exec_status);
        }

        int status = execute(inner, 0, cmd_line);
        exit(status);
    }
    // засовываем ребенка в группу с пгид = пид
    if (is_interactive) {
        setpgid(pid, pid);
    }

    if (bg) {
        // пид дочернего процесса у группы или самого шелла
        pid_t pgid = is_interactive ? pid : getpgrp();
        int job_id = add_job(pgid, cmd_line, &pid, 1);
        printf("[%d] %d\n", job_id, (int)pid);
        return 0;
    }

    // передаём управление терминалом
    if (has_tty) {
        take_terminal_control(pid);
    }

    // ожидаем завершения, игнорируя прерывания waitpid
    int status = 0;
    pid_t w;
    do {
        w = waitpid(pid, &status, WUNTRACED);
    } while (w < 0 && errno == EINTR);  // остановились - пофиг, нам надо закончиться

    // возвращаем управление терминалом
    restore_terminal_control(has_tty);

    if (w < 0) {
        perror("waitpid");
        return 1;
    }

    // если процесс был остановлен, добавляем задание в таблицу jobs
    if (WIFSTOPPED(status)) {
        ProcState st = PROC_STOPPED;
        record_stopped_job(pid, cmd_line, &pid, 1, &st);
        return 128 + WSTOPSIG(status);
    }

    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}
