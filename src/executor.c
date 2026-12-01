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

#define MAX_PIPE_LEN 256

Jobs job_table = {NULL, NULL, 0};
int next_job_id = 1;
Job *current_job = NULL;
Job *previous_job = NULL;

// Является ли функция встроенной
int is_builtin(char *name) {
    return (strcmp("echo", name) == 0 || strcmp("cd", name) == 0 || strcmp("pwd", name) == 0 ||
            strcmp("help", name) == 0 || strcmp("exit", name) == 0 || strcmp("jobs", name) == 0 ||
            strcmp("fg", name) == 0 || strcmp("bg", name) == 0 || strcmp("kill", name) == 0 ||
            strcmp("wait", name) == 0);
}

// Игнорируем сигналы
void set_signals_on_default(void) {
    signal(SIGINT, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
}

// Установка состояния JOB_STOPPED группе, если она была остановлена
/*void check_if_stopped(int job_id, int status1, int status2) {
    Job *job = find_job_by_id(job_id);
    if (job != NULL) {
        if (WIFSTOPPED(status1) || WIFSTOPPED(status2)) {
            job->state = JOB_STOPPED;
            printf("\n[%d]+  Stopped\t\t%s\n", job->id, job->command);
        } else {
            remove_job_by_id(job_id);
        }
    }
}*/

int take_terminal_control(pid_t pgid) {
    if (isatty(STDERR_FILENO) && tcgetpgrp(STDIN_FILENO) == getpgrp()) {
        return tcsetpgrp(STDIN_FILENO, pgid) == 0;
    }
    return 0;
}

void restore_terminal_control(int had_control) {
    if (had_control) {
        tcsetpgrp(STDIN_FILENO, getpgrp());
    }
}

void record_stopped_job(pid_t pgid, const char *cmd_line, pid_t *pids, int count, ProcState *proc_states) {
    int job_id = add_job(pgid, cmd_line, pids, count);
    Job *job = find_job_by_id(job_id);
    if (job != NULL) {
        if (proc_states != NULL && count > 0) {
            ProcNode *cur = job->proc_list;
            int idx = 0;
            while (cur != NULL && idx < count) {
                cur->state = proc_states[idx];
                cur = cur->next;
                idx++;
            }
        }
        job->state = JOB_STOPPED;
        update_job_pointers();
        printf("\n[%d]+  Stopped\t\t%s\n", job->id, job->command);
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
        } else { // GG
            target_fd = STDOUT_FILENO;
            flags = O_WRONLY | O_CREAT | O_APPEND;
        }
        int fd = open(cur->redir.fname, flags, 0644);
        if (fd < 0) {
            fprintf(stderr, "mysh: %s: %s\n", cur->redir.fname, strerror(errno));
            return 1;
        }

        if (dup2(fd, target_fd) < 0) {
            fprintf(stderr, "mysh: %s: %s\n", cur->redir.fname, strerror(errno));
            close(fd);
            return -1;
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
    fprintf(stderr, "mysh: %s: command not found\n", args[0]);
    exit(127);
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
    execute(node->binary.left, bg2 || bg, cmd_line);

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

// Собираем все ноды пайплайна в один список и запоминаем их количество
void collect_pipeline(ExprNode *node, ExprNode **cmds, int *count) {
    if (node == NULL) {
        return;
    }
    if (node->type == NODE_PIPELINE && node->binary.op == OP_PIPE) {
        collect_pipeline(node->binary.left, cmds, count);
        collect_pipeline(node->binary.right, cmds, count);
    } else if (node != NULL) {
        cmds[(*count)++] = node;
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
    
    ExprNode *cmds[MAX_PIPE_LEN];
    int count = 0;
    collect_pipeline(node, cmds, &count);

    if (count <= 0) {
        return 0;
    } else if (count == 1) {
        return execute(cmds[0], bg, cmd_line);
    }

    int has_tty = isatty(STDIN_FILENO) && (tcgetpgrp(STDIN_FILENO) == getpgrp());

    int num_pipes = count - 1;
    int pipefds[num_pipes][2];

    for (int i = 0; i < num_pipes; i++) {
        if (pipe(pipefds[i]) < 0) {
            fprintf(stderr, "execute_pipeline: pipe\n");
            exit(1);
        }
    }

    pid_t pids[MAX_PIPE_LEN];
    pid_t pgid = 0;

    for (int i = 0; i < count; ++i) {
        pid_t pid = fork();

        if (pid < 0) {
            fprintf(stderr, "Execute_pipeline: fork\n");
            exit(1);
        } else if (pid == 0) {
            if (i == 0) {
                pgid = getpid();
            }
            setpgid(0, pgid);

            set_signals_on_default();
            if (!bg && has_tty) {
                tcsetpgrp(STDIN_FILENO, pgid);
            }

            

            if (i > 0) {
                if (dup2(pipefds[i - 1][0], STDIN_FILENO) < 0) {
                    fprintf(stderr, "Execute_pipeline: dup2\n");
                    exit(1);
                }
            }

            if (i < num_pipes) {
                if (dup2(pipefds[i][1], STDOUT_FILENO) < 0) {
                    fprintf(stderr, "Execute_pipeline: dup2\n");
                    exit(1);
                }
            }

            for (int j = 0; j < num_pipes; ++j) {
                close(pipefds[j][0]);
                close(pipefds[j][1]);
            }

            if (cmds[i] == NULL) {
                continue;
            } else if (cmds[i]->type == NODE_SIMPLE) {
                if (apply_redirections(cmds[i]->simple.redirs) != 0) {
                    exit(1);
                }
                char **args = cmds[i]->simple.args;
                int builtin_status = execute_builtin(args);
                if (builtin_status != -1) {
                    exit(builtin_status);
                }
                execvp(args[0], args);
                fprintf(stderr, "mysh: %s: command not found\n", args[0]);
                exit(127);
            } else if (cmds[i]->type == NODE_SUBSHELL) {
                if (apply_redirections(cmds[i]->subshell.redirs) != 0) {
                    exit(1);
                }
                
                int status = execute(cmds[i]->subshell.inner, 0, cmd_line);
                exit(status);
            } else {
                fprintf(stderr, "Error: unexpected node type %d in pipeline\n", cmds[i]->type);
                exit(1);
            }
        } else {
            // Устанавливаем пид группы
            if (i == 0) {
                pgid = pid;
            }
            setpgid(pid, pgid);
            pids[i] = pid;
        }
    }

    for (int i = 0; i < num_pipes; i++) {
        close(pipefds[i][0]);
        close(pipefds[i][1]);
    }

    if (bg) {
        int job_id = add_job(pgid, cmd_line, pids, count);
        printf("[%d] %d\n", job_id, (int)pids[count - 1]);
        return 0;
    }

    int had_tty = take_terminal_control(pgid);

    ProcState proc_states[MAX_PIPE_LEN];
    for (int i = 0; i < count; i++) {
        proc_states[i] = PROC_RUNNING;
    }

    int last_status = 0;
    int stopped = 0;

    while (1) {
        int status = 0;
        pid_t w;
        do {
            w = waitpid(-pgid, &status, WUNTRACED);
        } while (w < 0 && errno == EINTR);

        if (w < 0) {
            if (errno == ECHILD) {
                break;
            }
            perror("waitpid");
            break;
        }

        int idx = -1;
        for (int i = 0; i < count; ++i) {
            if (pids[i] == w) {
                idx = i;
                break;
            }
        }

        if (WIFSTOPPED(status)) {
            if (idx >= 0) {
                proc_states[idx] = PROC_STOPPED;
            }
            stopped = 1;
            break;
        }

        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            if (idx >= 0) {
                proc_states[idx] = PROC_DONE;
            }
            if (w == pids[count - 1]) {
                if (WIFEXITED(status)) {
                    last_status =  WEXITSTATUS(status);
                } else if (WIFSIGNALED(status)) {
                    last_status =  128 + WTERMSIG(status);
                } else {
                    last_status = 1;
                }
            }
        }
    }

    restore_terminal_control(had_tty);

    if (stopped) {
        record_stopped_job(pgid, cmd_line, pids, count, proc_states);
        return 128 + SIGTSTP;
    }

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

    if (bg == 0 && is_builtin(args[0])) {
        if (strcmp(args[0], "cd") == 0) {
            return builtin_cd(args);
        }

        int saved_stdout = dup(STDOUT_FILENO);
        int saved_stdin = dup(STDIN_FILENO);

        if (apply_redirections(node->simple.redirs) != 0) {
            dup2(saved_stdout, STDOUT_FILENO);
            dup2(saved_stdin, STDIN_FILENO);
            close(saved_stdout);
            close(saved_stdin);
            return 1;
        }

        int status = execute_builtin(args);

        fflush(stdout);
        dup2(saved_stdout, STDOUT_FILENO);
        dup2(saved_stdin, STDIN_FILENO);
        close(saved_stdout);
        close(saved_stdin);

        return status;
    }
    
    int has_tty = isatty(STDIN_FILENO) && (tcgetpgrp(STDIN_FILENO) == getpgrp());

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "execute_simple: fork\n");
        exit(1);
    } else if (pid == 0) {
        setpgid(0, 0);

        set_signals_on_default();
        if (!bg && has_tty) {
            tcsetpgrp(STDIN_FILENO, getpid());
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
        fprintf(stderr, "mysh: %s: command not found\n", args[0]);
        exit(127);
    }

    setpgid(pid, pid);
    
    if (bg) {
        int job_id = add_job(pid, cmd_line, &pid, 1);
        printf("[%d] %d\n", job_id, (int)pid);
        return 0;
    }

    int had_tty = take_terminal_control(pid);

    int status = 0;
    pid_t w;
    do {
        w = waitpid(pid, &status, WUNTRACED);
    } while (w < 0 && errno == EINTR);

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

    int has_tty = isatty(STDIN_FILENO) && (tcgetpgrp(STDIN_FILENO) == getpgrp());

    pid_t pid = fork();
    if (pid < 0) {
        perror("pid");
        exit(1);
    } else if (pid == 0) {
        setpgid(0, 0);

        set_signals_on_default();
        if (!bg && has_tty) {
            tcsetpgrp(STDIN_FILENO, getpid());
        }

        if (apply_redirections(node->subshell.redirs) != 0) {
            exit(1);
        }
        int status = execute(node->subshell.inner, 0, cmd_line);
        exit(status);
    }
    
    setpgid(pid, pid);

    if (bg) {
        int job_id = add_job(pid, cmd_line, &pid, 1);
        printf("[%d] %d\n", job_id, (int)pid);
        return 0;
    }

    int had_tty = take_terminal_control(pid);

    int status = 0;
    pid_t w;
    do {
        w = waitpid(pid, &status, WUNTRACED);
    } while (w < 0 && errno == EINTR);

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
