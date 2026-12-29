#include "builtins.h"
#include "jobs.h"
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <errno.h>
#include <limits.h>
#include <ctype.h>
#include "vars.h"
#include "arithmetic/aeval.h"
#include <sys/resource.h>

extern int is_interactive;
extern int shell_last_status;
extern pid_t shell_process_pid;

int warned_about_stopped_jobs = 0;

volatile sig_atomic_t wait_interrupted = 0;

void wait_sigint_handler(int sig) {
    wait_interrupted = sig;
}

Builtin builtins[] = {{"cd", builtin_cd},         {"pwd", builtin_pwd},
                      {"exit", builtin_exit},     {"exec", builtin_exec},
                      {"echo", builtin_echo},     {"help", builtin_help},
                      {"jobs", builtin_jobs},     {"fg", builtin_fg},
                      {"bg", builtin_bg},         {"kill", builtin_kill},
                      {"wait", builtin_wait},     {"umask", builtin_umask},
                      {"disown", builtin_disown}, {"set", builtin_set},
                      {"unset", builtin_unset},   {"export", builtin_export},
                      {"test", builtin_test},     {"let", builtin_let},
                      {"ulimit", builtin_ulimit}, {NULL, NULL}};

// Ишем встроенную функцию в массиве builtins
int execute_builtin(char **args) {
    if (args[0] == NULL) {
        return 0;
    }
    for (int i = 0; builtins[i].name != NULL; ++i) {
        if (strcmp(args[0], builtins[i].name) == 0) {
            return builtins[i].func(args);
        }
    }
    return -1;
}

// меняем директорию
int builtin_cd(char **args) {
    const char *path = args[1];
    if (path == NULL) {
        // берём домашний каталог из переменной окружения HOME
        path = getenv("HOME");
        if (path == NULL) {
            fprintf(stderr, "cd: HOME not set\n");
            return 1;
        }
    }
    // меняем текущий каталог
    if (chdir(path) != 0) {
        fprintf(stderr, "cd\n");
        return 1;
    }
    return 0;
}

// Закругляемся
int builtin_exit(char **args) {
    int status = shell_last_status;

    if (args[1] != NULL && args[2] != NULL) {
        fprintf(stderr, "exit: too many arguments\n");
        return 1;
    }

    // меняем статус возврата на аргумент
    if (args[1] != NULL) {
        int value;
        char extra;
        // exit a - ошибка
        if (sscanf(args[1], "%d%c", &value, &extra) != 1 || value < 0 || value > 255) {
            fprintf(stderr, "exit: numeric argument required (0-255)\n");
            return 2;
        }
        status = value;
    }

    // Если мы внутри шелла
    if (getpid() == shell_process_pid && is_interactive) {
        int has_stopped = 0;
        for (Job *job = job_table.head; job != NULL; job = job->next) {
            if (has_stopped_procs(job)) {
                has_stopped = 1;
                break;
            }
        }
        // предупреждаем, что есть остановленные процессы
        if (has_stopped && !warned_about_stopped_jobs) {
            fprintf(stderr, "There are stopped jobs.\n");
            warned_about_stopped_jobs = 1;
            return 1;
        }

        // всем отправляем СИГХАП
        for (Job *job = job_table.head; job != NULL; job = job->next) {
            if (job->state != JOB_DONE) {
                kill(-job->pgid, SIGHUP);
            }
        }

        // дополнительно будим остановленные, дабы те обработали СИГХАП
        // будем после, чтоб остановленыне процессы не успели ничего сделать
        for (Job *job = job_table.head; job != NULL; job = job->next) {
            if (job->state != JOB_DONE) {
                kill(-job->pgid, SIGCONT);
            }
        }
    }

    exit(status);
}

// запускаем программу вместо шелла
int builtin_exec(char **args) {
    // без аргументов ничего не делаем
    if (args[1] == NULL) {
        return 0;
    }
    char **envp = build_envp();
    if (envp == NULL) {
        return 1;
    }
    exec_with_env(args[1], &args[1], envp);
    int saved_errno = errno;
    free_envp(envp);
    errno = saved_errno;
    int status = errno == ENOENT ? 127 : 126;
    fprintf(stderr, "mysh: exec: %s: %s\n", args[1], strerror(errno));
    return status;
}

// получение текущего пути
int builtin_pwd(char **args) {
    (void)args; // заглушка от предупреждений
    char cwd[1024];
    if (getcwd(cwd, sizeof(cwd)) != NULL) {
        printf("%s\n", cwd);
        return 0;
    }
    fprintf(stderr, "pwd\n");
    return 1;
}

// вывод аргументов через пробел
int builtin_echo(char **args) {
    int i = 1;
    int flag = 0;
    // с флагом не добавляем перенос троки в конце
    if (args[1] != NULL && strcmp(args[1], "-n") == 0) {
        ++i;
        flag = 1;
    }
    while (args[i] != NULL) {
        printf("%s", args[i]);
        if (args[i + 1] != NULL) {
            printf(" ");
        }
        ++i;
    }
    if (!flag) {
        printf("\n");
    }
    return 0;
}

// Выводим или устанавливаем маску создания файлов.
// Маска задаётся в 8-ричной системе
int builtin_umask(char **args) {
    // нет аргументов - выводим текущую маску
    if (args[1] == NULL) {
        mode_t mask = umask(0); // umask возвращает значение предыдущей маски
        umask(mask);
        printf("%04d\n", (int)mask);
        return 0;
    }

    if (args[2] != NULL || args[1][0] == '\0' || args[1][0] == '-') {
        fprintf(stderr, "umask: invalid mask: %s\n", args[1]);
        return 1;
    }

    int mask = 0;
    // переводим 8-ричную запись числа в 10-ю форму
    for (const char *digit = args[1]; *digit != '\0'; ++digit) {
        if (*digit < '0' || *digit > '7') {
            fprintf(stderr, "umask: invalid mask: %s\n", args[1]);
            return 1;
        }
        mask = mask * 8 + (*digit - '0');
        if (mask > 0777) {
            fprintf(stderr, "umask: invalid mask: %s\n", args[1]);
            return 1;
        }
    }

    umask((mode_t)mask); // задаём маску
    return 0;
}

// Удаляем задание из таблицы и записываем его процессы в откреплённве процессы
int builtin_disown(char **args) {
    if (args[1] != NULL && args[2] != NULL) {
        fprintf(stderr, "disown: too many arguments\n");
        return 1;
    }

    update_jobs();
    // без аргументов открепляем текущее
    Job *job = args[1] == NULL ? get_cur_job() : find_job_by_spec(args[1]);
    if (job == NULL) {
        fprintf(stderr, "disown: no such job\n");
        return 1;
    }

    if (disown_job_processes(job) != 0) {
        fprintf(stderr, "disown: unable to track job processes\n");
        return 1;
    }
    remove_job(job);
    return 0;
}

// список встроенных команд и что они делают
int builtin_help(char **args) {
    (void)args;
    puts("| Команда | Назначение |");
    puts("|---------|-----------|");
    puts("| `cd [каталог]` | смена текущего каталога |");
    puts("| `pwd` | вывод текущего каталога |");
    puts("| `echo [-n] [аргументы]` | вывод аргументов |");
    puts("| `help` | краткая справка по встроенным командам |");
    puts("| `exit [код]` | завершение работы интерпретатора |");
    puts("| `exec [команда]` | запуск команды вместо интерпретатора |");
    puts("| `jobs` | список заданий |");
    puts("| `fg [%n]` | перевод задания на передний план |");
    puts("| `bg [%n]` | продолжение остановленного задания в фоне |");
    puts("| `disown [%n]` | удаление задания из таблицы заданий |");
    puts("| `umask [маска]` | просмотр или установка маски прав файлов |");
    puts("| `kill` | отправка сигнала процессу или заданию |");
    puts("| `wait [pid|%n]` | ожидание завершения заданий |");
    return 1;
}

/* Выводим список текущих заданий
Обновляем сам список, затем проходимся по нему */
int builtin_jobs(char **args) {
    (void)args;
    update_jobs();

    for (Job *job = job_table.head; job != NULL; job = job->next) {
        if (job->state == JOB_DONE) {
            continue;
        }
        char marker = ' ';
        if (job == get_cur_job()) {
            marker = '+';
        } else if (job == get_prev_job()) {
            marker = '-';
        }

        const char *state = job->state == JOB_RUNNING ? "Running" : "Stopped";
        printf("[%d]%c  %s\t\t%s\n", job->id, marker, state, job->command);
    }

    return 0;
}

/*Перевод программы на передний план
Доставем задание из таблицы, отправляем SICCONT,
передаём терминал, ждём конца, проверяем EXITSTATUS, обновляем таблицу */
int builtin_fg(char **args) {
    if (!is_interactive) {
        fprintf(stderr, "fg: job control is disabled in non-interactive mode\n");
        return 1;
    }

    // ищем
    Job *job = find_job_by_spec(args[1]);
    if (job == NULL) {
        fprintf(stderr, "no such job\n");
        return 1;
    }

    int job_id = job->id;
    pid_t pgid = job->pgid;
    pid_t shell_pgid = getpgrp();
    int has_tty = is_interactive && isatty(STDIN_FILENO) && (tcgetpgrp(STDIN_FILENO) == shell_pgid);

    // передаём управление терминалом
    if (has_tty) {
        if (tcsetpgrp(STDIN_FILENO, pgid) < 0) {
            fprintf(stderr, "tcsetpgrp\n");
            return 1;
        }
    }
    // будим
    if (kill(-job->pgid, SIGCONT) < 0) {
        fprintf(stderr, "kill sigcount\n");
        tcsetpgrp(STDIN_FILENO, shell_pgid);
        return 1;
    }

    set_procs_running(job);
    job->state = JOB_RUNNING;
    update_job_pointers();

    pid_t last_pid = 0;
    for (ProcNode *proc = job->proc_list; proc != NULL; proc = proc->next) {
        last_pid = proc->pid;
    }
    int result = 0;

    // стандартная обработка процессов задания
    while (1) {
        int status;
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
        if (w == last_pid) {
            if (WIFEXITED(status)) {
                result = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                result = 128 + WTERMSIG(status);
            }
        }
        if (WIFSTOPPED(status)) {
            result = 128 + WSTOPSIG(status);
        }

        // изменяем состояние процесса
        if (WIFSTOPPED(status)) {
            set_proc_state_by_pid(w, PROC_STOPPED);
        } else if (WIFEXITED(status) || WIFSIGNALED(status)) {
            set_proc_state_by_pid(w, PROC_DONE);
        }

        Job *cur = find_job_by_id(job_id);
        if (cur == NULL || calc_job_state(cur) == JOB_DONE || calc_job_state(cur) == JOB_STOPPED) {
            break;
        }
    }

    // возвращаем терминал шеллу
    if (has_tty) {
        if (tcsetpgrp(STDIN_FILENO, shell_pgid) < 0) {
            fprintf(stderr, "mysh: fg: failed to regain terminal control\n");
        }
    }

    Job *cur = find_job_by_id(job_id);
    if (cur != NULL && calc_job_state(cur) == JOB_STOPPED) {
        printf("\n[%d]+  Stopped\t\t%s\n", cur->id, cur->command ? cur->command : "");
    }
    update_jobs();
    return result;
}

/*Ищем задание в таблицу, отправляем SICCONT, обновляем таблицу*/
int builtin_bg(char **args) {
    if (!is_interactive) {
        fprintf(stderr, "bg: job control is disabled in non-interactive mode\n");
        return 1;
    }

    Job *job = find_job_by_spec(args[1]);
    if (job == NULL) {
        fprintf(stderr, "mysh: bg: no such job\n");
        return 1;
    }

    if (job->state == JOB_RUNNING) {
        printf("mysh: bg: Job is already in bg\n");
        return 1;
    }

    if (kill(-job->pgid, SIGCONT) < 0) {
        fprintf(stderr, "mysh: bg: kill\n");
        return 1;
    }

    set_procs_running(job);
    job->state = JOB_RUNNING;

    printf("[%d]  %s\n", job->id, job->command);
    update_job_pointers();
    return 0;
}

int parse_signame(char *signame) {
    if (signame[0] >= '0' && signame[0] <= '9') {
        return atoi(signame);
    }
    if (strncmp(signame, "SIG", 3) == 0) {
        signame += sizeof(char) * 3;
    }

    if (strcmp(signame, "TERM") == 0)
        return SIGTERM;
    if (strcmp(signame, "KILL") == 0)
        return SIGKILL;
    if (strcmp(signame, "INT") == 0)
        return SIGINT;
    if (strcmp(signame, "STOP") == 0)
        return SIGSTOP;
    if (strcmp(signame, "CONT") == 0)
        return SIGCONT;
    if (strcmp(signame, "HUP") == 0)
        return SIGHUP;
    if (strcmp(signame, "QUIT") == 0)
        return SIGQUIT;
    if (strcmp(signame, "USR1") == 0)
        return SIGUSR1;
    if (strcmp(signame, "USR2") == 0)
        return SIGUSR2;
    if (strcmp(signame, "ALRM") == 0)
        return SIGALRM;
    if (strcmp(signame, "PIPE") == 0)
        return SIGPIPE;

    return -1;
}

/*Отправка сигнала
Парсим имя и отправляем сигнал*/
int builtin_kill(char **args) {
    if (args[1] == NULL) {
        fprintf(stderr, "not enough args in kill: kill [-s sig | -sig] pid | jobspec ...\n");
        return 1;
    }

    int sig = SIGTERM;
    int arg_ind = 1;

    /*kill -s signame pid
    signame = имя сигнала или его номер
    ещё можно kill -SIGSTOP или kill -3*/
    if (args[1][0] == '-') {
        if (strcmp(args[1], "-s") == 0) {
            if (args[2] == NULL) {
                fprintf(stderr, "kill: option requires an arg\n");
                return 1;
            }
            sig = parse_signame(args[2]);
            arg_ind = 3;
        } else {
            sig = parse_signame(args[1] + 1);
            arg_ind = 2;
        }

        if (sig < 0) {
            fprintf(stderr, "wrong signal\n");
            return 1;
        }
    }

    if (args[arg_ind] == NULL) {
        fprintf(stderr, "not enough args in kill: kill [-s sig | -sig] pid | jobspec ...\n");
        return 1;
    }

    int status = 0;

    // отправляем всем аргументам либо ищем в таблице по %, либо сразу по пиду
    for (int i = arg_ind; args[i] != NULL; ++i) {
        char *target = args[i];
        int kill_ok = 1;

        if (target[0] == '%') { // отправляем сигнал заданию
            Job *job = find_job_by_spec(target);
            if (job == NULL) {
                fprintf(stderr, "no such job\n");
                status = 1;
                continue;
            }

            if (is_interactive) { // в интерактивном режиме просто группу
                if (kill(-job->pgid, sig) < 0) {
                    kill_ok = 0;
                    fprintf(stderr, "kill\n");
                    status = 1;
                }
            } else { // в неинтерактивном режиме в ручную, так как у всех пид шелла
                for (ProcNode *proc = job->proc_list; proc != NULL; proc = proc->next) {
                    // игнорируем ошибку "нет такого процесса"
                    if (proc->state != PROC_DONE && kill(proc->pid, sig) < 0 && errno != ESRCH) {
                        fprintf(stderr, "kill\n");
                        kill_ok = 0;
                        status = 1;
                    }
                }
            }
            if ((sig == SIGKILL || sig == SIGTERM) && kill_ok) {
                printf("[%d] terminated %s\n", job->id, job->command);
            }
        } else { // отправляем сигнал процессу
            pid_t pid = (pid_t)atoi(target);
            if (pid == 0 && target[0] != '0') {
                fprintf(stderr, "args should be process or jobs\n");
                status = 1;
                continue;
            }

            if (kill(pid, sig) < 0) {
                fprintf(stderr, "kill\n");
                kill_ok = 0;
                status = 1;
            }

            if ((sig == SIGKILL || sig == SIGTERM) && kill_ok) {
                printf("terminated process with pid %d\n", pid);
            }
        }
    }

    return status;
}

/*Ждём завершения либо всех заданий, либо конкретной группы,
либо процесса*/
int builtin_wait(char **args) {
    struct sigaction newmask = {0}, oldmask;
    newmask.sa_handler = wait_sigint_handler;
    sigemptyset(&newmask.sa_mask);
    wait_interrupted = 0;

    if (sigaction(SIGINT, &newmask, &oldmask) < 0) {
        perror("wait: sigaction");
        return 1;
    }

    int last_status = 0;

    // аргументов нет - ждём завершения всех заданий
    if (args[1] == NULL) {
        while (has_active_jobs()) {
            if (wait_interrupted) {
                update_jobs();
                sigaction(SIGINT, &oldmask, NULL);
                last_status = wait_interrupted;
                wait_interrupted = 0;
                return 128 + last_status;
            }
            int status;
            pid_t pid;
            do {
                pid = waitpid(-1, &status, WUNTRACED);
            } while (pid < 0 && errno == EINTR && !wait_interrupted);

            if (pid < 0) {
                if (wait_interrupted) {
                    update_jobs();
                    sigaction(SIGINT, &oldmask, NULL);
                    last_status = wait_interrupted;
                    wait_interrupted = 0;
                    return 128 + last_status;
                }
                break;
            }
            if (WIFSTOPPED(status)) {
                set_proc_state_by_pid(pid, PROC_STOPPED);
            } else if (WIFEXITED(status) || WIFSIGNALED(status)) {
                set_proc_state_by_pid(pid, PROC_DONE);
            }
        }
        update_jobs();
        if (wait_interrupted) {
            sigaction(SIGINT, &oldmask, NULL);
            last_status = wait_interrupted;
            wait_interrupted = 0;
            return 128 + last_status;
        }
        if (sigaction(SIGINT, &oldmask, NULL) < 0) {
            perror("wait: sigaction");
        }
        return 0;
    }

    // ждём именно аргумент
    char *target = args[1];
    Job *job = find_job_by_spec(target);

    if (target[0] == '%' || job != NULL) { // ждём завершения задания
        if (job == NULL) {
            fprintf(stderr, "no such job\n");
            sigaction(SIGINT, &oldmask, NULL);
            wait_interrupted = 0;
            return 1;
        }
        int job_id = job->id;
        pid_t pgid = job->pgid;

        while (1) {
            if (wait_interrupted) {
                update_jobs();
                sigaction(SIGINT, &oldmask, NULL);
                last_status = wait_interrupted;
                wait_interrupted = 0;
                return 128 + last_status;
            }
            Job *cur = find_job_by_id(job_id);
            if (cur == NULL || cur->state == JOB_DONE) {
                break;
            }
            int status = 0;
            pid_t p;

            do {
                p = waitpid(-pgid, &status, WUNTRACED);
            } while (p < 0 && errno == EINTR && !wait_interrupted);

            if (p < 0) { // все процессы группы уже завершились
                if (wait_interrupted) {
                    update_jobs();
                    sigaction(SIGINT, &oldmask, NULL);
                    last_status = wait_interrupted;
                    wait_interrupted = 0;
                    return 128 + last_status;
                }
                break;
            }

            if (WIFSTOPPED(status)) {
                set_proc_state_by_pid(p, PROC_STOPPED);
            } else if (WIFEXITED(status)) {
                set_proc_state_by_pid(p, PROC_DONE);
                last_status = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                set_proc_state_by_pid(p, PROC_DONE);
                last_status = 128 + WTERMSIG(status);
            }

            update_jobs();
        }
        wait_interrupted = 0;
        sigaction(SIGINT, &oldmask, NULL);
        return last_status;
    } else { // по пиду
        pid_t pid = (pid_t)atoi(target);
        if (pid <= 0) {
            fprintf(stderr, "pid or job spec not found\n");
            sigaction(SIGINT, &oldmask, NULL);
            wait_interrupted = 0;
            return 127;
        }

        int status;
        pid_t w;

        if (wait_interrupted) {
            update_jobs();
            sigaction(SIGINT, &oldmask, NULL);
            last_status = wait_interrupted;
            wait_interrupted = 0;
            return 128 + last_status;
        }

        do {
            w = waitpid(pid, &status, WUNTRACED);
        } while (w < 0 && errno == EINTR && !wait_interrupted);

        if (w < 0) {
            if (wait_interrupted) {
                update_jobs();
                sigaction(SIGINT, &oldmask, NULL);
                last_status = wait_interrupted;
                wait_interrupted = 0;
                return 128 + last_status;
            }
            fprintf(stderr, "wait\n");
            sigaction(SIGINT, &oldmask, NULL);
            return 127;
        }
        if (WIFSTOPPED(status)) {
            set_proc_state_by_pid(w, PROC_STOPPED);
        } else if (WIFEXITED(status)) {
            set_proc_state_by_pid(w, PROC_DONE);
            last_status = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            set_proc_state_by_pid(w, PROC_DONE);
            last_status = 128 + WTERMSIG(status);
        }
        update_jobs();
    }

    if (sigaction(SIGINT, &oldmask, NULL) < 0) {
        perror("wait: sigaction");
    }
    wait_interrupted = 0;
    return last_status;
}

// устанавливаем имя переменной
int builtin_set(char **args) {
    if (args[1] == NULL || args[2] == NULL || args[3] != NULL) {
        fprintf(stderr, "Should be 2 args: set name value\n");
        return 1;
    }
    if (var_name_is_ok(args[1]) == 0) { // 1-й аргумент - имя переменной
        fprintf(stderr, "Wrong var name: [A-Za-z_][A-Za-z0-9_]*\n");
        return 1;
    }
    return set_var_value(args[1], args[2]); // 2-й аргумент - значение переменной
}

// удаление функции
int builtin_unset(char **args) {
    if (args[1] == NULL || args[2] != NULL) {
        fprintf(stderr, "Should be 1 arg: unset name\n");
        return 1;
    }
    if (var_name_is_ok(args[1]) == 0) {
        fprintf(stderr, "Wrong var name: [A-Za-z_][A-Za-z0-9_]*\n");
        return 1;
    }
    return delete_var(args[1]);
}

// делаем переменную экспортированной
int builtin_export(char **args) {
    if (args[1] == NULL || args[2] != NULL) {
        fprintf(stderr, "Should be 1 arg: export name\n");
        return 1;
    }
    if (var_name_is_ok(args[1]) == 0) {
        fprintf(stderr, "Wrong var name: [A-Za-z_][A-Za-z0-9_]*\n");
        return 1;
    }
    return set_var_exported(args[1]);
}

int is_file_op(char *op) {
    return strcmp(op, "-e") == 0 || strcmp(op, "-f") == 0 || strcmp(op, "-d") == 0 ||
           strcmp(op, "-r") == 0 || strcmp(op, "-w") == 0 || strcmp(op, "-x") == 0;
}

int is_line_op(char *op) {
    return strcmp(op, "-z") == 0 || strcmp(op, "-n") == 0 || strcmp(op, "=") == 0 ||
           strcmp(op, "!=") == 0;
}

int is_num_op(char *op) {
    return strcmp(op, "-eq") == 0 || strcmp(op, "-ne") == 0 || strcmp(op, "-lt") == 0 ||
           strcmp(op, "-le") == 0 || strcmp(op, "-gt") == 0 || strcmp(op, "-ge") == 0;
}

int is_num(char *arg) {
    if (arg == NULL) {
        return 0;
    }
    if (arg[0] == '-' || arg[0] == '+') {
        ++arg;
    }
    int len = strlen(arg);
    if (len == 0) {
        return 0;
    }
    for (int i = 0; i < len; ++i) {
        if (!isdigit(arg[i])) {
            return 0;
        }
    }
    return 1;
}

int is_neg_op(char *op) {
    return strcmp(op, "!") == 0;
}

//
int builtin_test(char **args) {
    /* ! - отрицание результата, -е - файл существует,
    -f - обычный файл, -d - каталог, -r, -w, -x - доступен
    для чтения, записи или письма
    -z - пустая строка, -n - непустая строка, = и != -
    равенство и неравенство строк
    -eq, -ne - числа равны или не равны, -lt, -le - < или <=^
    -gt, ge - >, >=     */

    if (!args || args[1] == NULL) { // пустое выражение считаем ложным
        return 1;
    }

    int neg = is_neg_op(args[1]);
    int ind = neg ? 2 : 1;

    if (args[ind] == NULL) {
        fprintf(stderr, "test: missing argument\n");
        return 2;
    }

    if (args[ind + 1] == NULL) {
        if (is_file_op(args[ind]) || is_line_op(args[ind]) || is_num_op(args[ind])) {
            fprintf(stderr, "test: missing operand after %s\n", args[ind]);
            return 2;
        }
        // test word - 0, test ! word - 1
        int non_empty = args[ind][0] != '\0';
        return (neg ? !non_empty : non_empty) ? 0 : 1;
    }

    if (is_file_op(args[ind])) {
        if (args[ind + 2] != NULL) {
            fprintf(stderr, "test: too many arguments\n");
            return 2;
        }
        char *path = args[ind + 1];
        struct stat st;
        if (strcmp(args[ind], "-e") == 0) {
            int ok = (stat(path, &st) == 0);
            return (neg ? !ok : ok) ? 0 : 1;
        } else if (strcmp(args[ind], "-f") == 0) {
            int ok = (stat(path, &st) == 0 && S_ISREG(st.st_mode));
            return (neg ? !ok : ok) ? 0 : 1;
        } else if (strcmp(args[ind], "-d") == 0) {
            int ok = (stat(path, &st) == 0 && S_ISDIR(st.st_mode));
            return (neg ? !ok : ok) ? 0 : 1;
        } else if (strcmp(args[ind], "-r") == 0) {
            int ok = (access(path, R_OK) == 0); // access - есть ли доступ
            return (neg ? !ok : ok) ? 0 : 1;
        } else if (strcmp(args[ind], "-w") == 0) {
            int ok = (access(path, W_OK) == 0);
            return (neg ? !ok : ok) ? 0 : 1;
        } else if (strcmp(args[ind], "-x") == 0) {
            int ok = (access(path, X_OK) == 0);
            return (neg ? !ok : ok) ? 0 : 1;
        }
    } else if (is_line_op(args[ind])) {
        if (args[ind + 2] != NULL) {
            fprintf(stderr, "test: too many arguments\n");
            return 2;
        }

        char *line = args[ind + 1];
        if (strcmp(args[ind], "-z") == 0) {
            int ok = (line[0] == '\0');
            return (neg ? !ok : ok) ? 0 : 1;
        } else if (strcmp(args[ind], "-n") == 0) {
            int ok = (line[0] != '\0');
            return (neg ? !ok : ok) ? 0 : 1;
        }

        fprintf(stderr, "test: %s: unary operator expected\n", args[ind]);
        return 2;
    } else if (args[ind + 2] == NULL) {
        fprintf(stderr, "test: missing operand after %s\n", args[ind + 1]);
        return 2;
    } else if (is_line_op(args[ind + 1])) {
        if (args[ind + 3] != NULL) {
            fprintf(stderr, "test: too many arguments\n");
            return 2;
        }

        char *line1 = args[ind];
        char *line2 = args[ind + 2];

        if (strcmp(args[ind + 1], "=") == 0) {
            int ok = (strcmp(line1, line2) == 0);
            return (neg ? !ok : ok) ? 0 : 1;
        } else if (strcmp(args[ind + 1], "!=") == 0) {
            int ok = (strcmp(line1, line2) != 0);
            return (neg ? !ok : ok) ? 0 : 1;
        }

        fprintf(stderr, "test: %s: binary operator expected\n", args[ind + 1]);
        return 2;
    } else if (is_num_op(args[ind + 1])) {
        if (args[ind + 3] != NULL) {
            fprintf(stderr, "test: too many arguments\n");
            return 2;
        }
        if (is_num(args[ind]) == 0 || is_num(args[ind + 2]) == 0) {
            fprintf(stderr, "test: not num operands for num operation\n");
            return 2;
        }

        int n1 = atoi(args[ind]);
        int n2 = atoi(args[ind + 2]);

        int ok = 0;
        if (strcmp(args[ind + 1], "-eq") == 0) {
            ok = (n1 == n2);
        } else if (strcmp(args[ind + 1], "-ne") == 0) {
            ok = (n1 != n2);
        } else if (strcmp(args[ind + 1], "-lt") == 0) {
            ok = (n1 < n2);
        } else if (strcmp(args[ind + 1], "-le") == 0) {
            ok = (n1 <= n2);
        } else if (strcmp(args[ind + 1], "-gt") == 0) {
            ok = (n1 > n2);
        } else if (strcmp(args[ind + 1], "-ge") == 0) {
            ok = (n1 >= n2);
        }
        return (neg ? !ok : ok) ? 0 : 1;
    }

    if (args[ind + 2] != NULL && args[ind + 3] != NULL) {
        fprintf(stderr, "test: too many arguments\n");
    } else {
        fprintf(stderr, "test: invalid expression\n");
    }
    return 2;
}

int builtin_let(char **args) {
    if (!args[1]) {
        fprintf(stderr, "let: expected an expression\n");
        return 1;
    }

    int64_t value = 0;
    for (int i = 1; args[i]; ++i) {
        char *error = NULL;
        AASTNode *root = aast_create(args[i], &error);
        if (!root) {
            fprintf(stderr, "let: %s\n", error ? error : "parse error");
            return 1;
        }
        int status = aast_evaluate(root, &value, &error);
        aast_free(root);
        if (status != 0) {
            fprintf(stderr, "let: %s\n", error ? error : "evaluation error");
            return 1;
        }
    }
    if (value != 0) {
        return 0;
    }
    return 1;
}

// получение или задание ресурсов процесса
int builtin_ulimit(char **args) {
    if (args[1] == NULL) {
        fprintf(stderr, "ulimit: usage: ulimit (-n | -t | -v) [value]\n");
        return 1;
    }

    /*Выбор ресурса
    -n - число открытых файловых дескрипторов
    -t - процессорное время в секундах ( RLIMIT_CPU)
    -v -объём виртуальной памяти в КиБ ( RLIMIT_AS)  */
    int res;
    if (strcmp(args[1], "-n") == 0) {
        res = RLIMIT_NOFILE;
    } else if (strcmp(args[1], "-t") == 0) {
        res = RLIMIT_CPU;
    } else if (strcmp(args[1], "-v") == 0) {
        res = RLIMIT_AS;
    } else {
        fprintf(stderr, "ulimit: usage: ulimit (-n | -t | -v) [value]\n");
        return 1;
    }

    struct rlimit rl; // 2 поля - мягкое и жёсткое ограничение
    if (getrlimit(res, &rl) != 0) {
        perror("ulimit: getrlimit");
        return 1;
    }

    if (args[2] == NULL) {
        if (rl.rlim_cur == RLIM_INFINITY) { // ограничений нет
            printf("unlimited\n");
        } else {
            // при -v из байтов переводим значение в килобайты
            rlim_t shown = (res == RLIMIT_AS) ? (rl.rlim_cur / 1024) : rl.rlim_cur;
            printf("%llu\n", shown);
        }
        return 0;
    }

    if (args[3] != NULL) {
        fprintf(stderr, "ulimit: too many arguments\n");
        return 1;
    }

    unsigned long long value;
    if (strcmp(args[2], "unlimited") == 0) {
        value = RLIM_INFINITY;
    } else if (args[2][0] == '\0' || args[2][0] == '-' || isspace(args[2][0])) {
        fprintf(stderr, "ulimit: invalid number: %s\n", args[2]);
        return 1;
    } else {
        errno = 0;
        char *end = NULL;
        value = strtoull(args[2], &end, 10);
        if (errno != 0 || end == args[2] || *end != '\0') {
            fprintf(stderr, "ulimit: invalid number: %s\n", args[2]);
            return 1;
        }
        if (res == RLIMIT_AS) {
            // для -v килобайты в байты переводим
            if (value > ULLONG_MAX / 1024ULL) {
                fprintf(stderr, "ulimit: value out of range: %s\n", args[2]);
                return 1;
            }
            value *= 1024ULL;
        }
    }

    rl.rlim_cur = value;
    rl.rlim_max = value;

    if (setrlimit(res, &rl) != 0) {
        perror("ulimit: setrlimit");
        return 1;
    }

    return 0;
}
