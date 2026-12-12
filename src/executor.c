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
            strcmp("exec", name) == 0);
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

// Запуск команды. Сначала как встроенная, затем через exec
void launch_command(ExprNode *node) {
    if (node == NULL || node->simple.args == NULL || node->simple.args[0] == NULL) {
        exit(0);
    }
    char **args = node->simple.args;

    if (args == NULL || args[0] == NULL) {
        exit(0);
    }

    if (apply_redirections(node->simple.redirs) != 0) {
        exit(1);
    }

    int builtin_status = execute_builtin(args);
    if (builtin_status != -1) {
        exit(builtin_status);
    }

    execvp(args[0], args);
    int exec_status = errno == ENOENT ? 127 : 126;
    fprintf(stderr, "mysh: %s: %s\n", args[0], strerror(errno));
    exit(exec_status);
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
        int new_capacity = *capacity == 0 ? 8 : *capacity * 2;
        ExprNode **new_cmds = realloc(*cmds, sizeof(**cmds) * (size_t)new_capacity);
        if (new_cmds == NULL) {
            return -1;
        }
        *cmds = new_cmds;
        int *new_pipe_stderr = realloc(*pipe_stderr, sizeof(**pipe_stderr) * (size_t)new_capacity);
        if (new_pipe_stderr == NULL) {
            return -1;
        }
        *pipe_stderr = new_pipe_stderr;
        for (int i = *capacity; i < new_capacity; ++i) {
            (*pipe_stderr)[i] = 0;
        }
        *capacity = new_capacity;
    }
    (*cmds)[(*count)++] = command;
    return 0;
}

int collect_pipeline(ExprNode *node, ExprNode ***cmds, int **pipe_stderr, int *count, int *capacity) {
    if (node == NULL) {
        return 0;
    }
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
    return append_pipeline_command(cmds, pipe_stderr, count, capacity, node);
}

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
    int *pipe_stderr = NULL;
    int count = 0;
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
        int status = execute(cmds[0], bg, cmd_line);
        free(cmds);
        free(pipe_stderr);
        return status;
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
    int previous_read = -1;
    int started = 0;
    pid_t pgid = 0;

    for (int i = 0; i < count; ++i) {
        int current_pipe[2] = {-1, -1};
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

        fflush(NULL);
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
            if (is_interactive) {
                if (i == 0) {
                    pgid = getpid();
                }
                setpgid(0, pgid);
            } else {
                pgid = getpgrp();
            }

            set_signals_on_default();
            if (!bg) {
                child_take_terminal_control(pgid, has_tty);
            }

            if (previous_read >= 0 && dup2(previous_read, STDIN_FILENO) < 0) {
                perror("mysh: dup2");
                _exit(1);
            }
            if (current_pipe[1] >= 0 && dup2(current_pipe[1], STDOUT_FILENO) < 0) {
                perror("mysh: dup2");
                _exit(1);
            }

            if (previous_read >= 0) {
                close(previous_read);
            }
            if (current_pipe[0] >= 0) {
                close(current_pipe[0]);
            }
            if (current_pipe[1] >= 0) {
                close(current_pipe[1]);
            }

            ExprNode *command = cmds[i];
            if (command == NULL) {
                _exit(0);
            }

            ExprNode *redirs = command->type == NODE_SIMPLE ? command->simple.redirs : command->subshell.redirs;
            if (apply_redirections(redirs) != 0) {
                _exit(1);
            }

            if (i + 1 < count && pipe_stderr[i] && dup2(STDOUT_FILENO, STDERR_FILENO) < 0) {
                perror("mysh: dup2");
                _exit(1);
            }

            if (command->type == NODE_SIMPLE) {
                char **args = command->simple.args;
                int builtin_status = execute_builtin(args);
                if (builtin_status != -1) {
                    fflush(stdout);
                    fflush(stderr);
                    _exit(builtin_status);
                }

                execvp(args[0], args);
                int exec_status = errno == ENOENT ? 127 : 126;
                fprintf(stderr, "mysh: %s: %s\n", args[0], strerror(errno));
                _exit(exec_status);
            }
            if (command->type == NODE_SUBSHELL) {
                int status = execute(command->subshell.inner, 0, cmd_line);
                fflush(stdout);
                fflush(stderr);
                _exit(status);
            }

            fprintf(stderr, "mysh: unexpected node type %d in pipeline\n", command->type);
            _exit(1);
        }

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
    int stopped_status = 128 + SIGTSTP;
    for (int i = 0; i < count; ++i) {
        int status = 0;
        pid_t waited;
        do {
            waited = waitpid(pids[i], &status, WUNTRACED);
        } while (waited < 0 && errno == EINTR);  // остановились - пофиг, нам надо закончиться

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

        fflush(stdout);
        fflush(stderr);
        dup2(saved_stdout, STDOUT_FILENO);
        dup2(saved_stdin, STDIN_FILENO);
        dup2(saved_stderr, STDERR_FILENO);
        close(saved_stdout);
        close(saved_stdin);
        close(saved_stderr);

        return status;
    }
    
    int has_tty = is_interactive && isatty(STDIN_FILENO) && (tcgetpgrp(STDIN_FILENO) == getpgrp());

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "execute_simple: fork\n");
        exit(1);
    } else if (pid == 0) {
        if (is_interactive) {
            setpgid(0, 0);
        }

        set_signals_on_default();
        if (!bg) {
            child_take_terminal_control(getpgrp(), has_tty);
        }

        if (apply_redirections(node->simple.redirs) != 0) {
            exit(1);
        }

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

    if (is_interactive) {
        setpgid(pid, pid);
    }
    
    if (bg) {
        pid_t pgid = is_interactive ? pid : getpgrp();
        int job_id = add_job(pgid, cmd_line, &pid, 1);
        printf("[%d] %d\n", job_id, (int)pid);
        return 0;
    }

    int had_tty = has_tty;
    if (had_tty) {
        take_terminal_control(pid);
    }

    int status = 0;
    pid_t w;
    do {
        w = waitpid(pid, &status, WUNTRACED);
    } while (w < 0 && errno == EINTR); // остановились - пофиг, нам надо закончиться

    restore_terminal_control(had_tty);

    if (w < 0) {
        perror("waitpid");
        return 1;
    }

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

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) {
        perror("pid");
        exit(1);
    } else if (pid == 0) {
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
        int status = execute(node->subshell.inner, 0, cmd_line);
        exit(status);
    }
    
    if (is_interactive) {
        setpgid(pid, pid);
    }

    if (bg) {
        pid_t pgid = is_interactive ? pid : getpgrp();
        int job_id = add_job(pgid, cmd_line, &pid, 1);
        printf("[%d] %d\n", job_id, (int)pid);
        return 0;
    }

    int had_tty = has_tty;
    if (had_tty) {
        take_terminal_control(pid);
    }

    int status = 0;
    pid_t w;
    do {
        w = waitpid(pid, &status, WUNTRACED);
    } while (w < 0 && errno == EINTR);  // остановились - пофиг, нам надо закончиться

    restore_terminal_control(had_tty);

    if (w < 0) {
        perror("waitpid");
        return 1;
    }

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
