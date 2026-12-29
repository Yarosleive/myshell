#include "jobs.h"
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <sys/wait.h>

// определяем состояние задания по его процессам
JobState calc_job_state(Job *j) {
    if (j == NULL || j->proc_list == NULL) {
        return JOB_DONE;
    }

    int all_done = 1;
    int stopped_contained = 0;
    ProcNode *proc = j->proc_list;
    while (proc != NULL) {
        /*Если хотя бы 1 процесс остановлен, остановлено всё задание
        Если хотя бы 1 процесс выполняется, выполняется всё задание*/
        if (proc->state == PROC_STOPPED) {
            stopped_contained = 1;
        } else if (proc->state == PROC_RUNNING) {
            all_done = 0;
        }
        proc = proc->next;
    }
    if (!all_done) {
        return JOB_RUNNING;
    } else if (stopped_contained) {
        return JOB_STOPPED;
    }
    return JOB_DONE;
}

// Создаем нод процесса
ProcNode *make_proc_node(pid_t pid) {
    ProcNode *new = malloc(sizeof(ProcNode));
    if (new == NULL) {
        perror("malloc");
        exit(1);
    }
    new->next = NULL;
    new->pid = pid;
    new->state = PROC_RUNNING;
    return new;
}

// Лист нодов процесса
ProcNode *make_proc_list(pid_t pids[], int len) {
    if (len == 0) {
        return NULL;
    }
    ProcNode *new = make_proc_node(pids[0]);
    new->next = make_proc_list(pids + 1, len - 1);
    return new;
}

// Очищаем список процессов
void free_proc_list(ProcNode *proc) {
    ProcNode *prev = NULL;
    ProcNode *cur = proc;
    while (cur != NULL) {
        prev = cur;
        cur = cur->next;
        free(prev);
    }
}

// создаем задание, передавая номер, пгид, пиды процессов, длину и текст команды
Job *make_job(int id, pid_t pgid, pid_t pids[], int len, const char *command) {
    Job *new = malloc(sizeof(Job));
    new->id = id;
    new->pgid = pgid;
    new->proc_list = make_proc_list(pids, len);
    new->len = len;

    new->command = command != NULL ? strdup(command) : NULL;
    new->prev = NULL;
    new->next = NULL;
    new->state = calc_job_state(new);
    return new;
}

// очищаем задание
void free_job(Job *j) {
    if (j == NULL) {
        return;
    }
    free_proc_list(j->proc_list);
    free(j->command);
    free(j);
}

// инициализируем таблицу и список отделённых заданий
void init_jobs() {
    DisownedProc *disowned = disowned_procs;
    while (disowned != NULL) {
        DisownedProc *next = disowned->next;
        free(disowned);
        disowned = next;
    }
    disowned_procs = NULL;
    job_table.head = NULL;
    job_table.tail = NULL;
    job_table.size = 0;
    next_job_id = 1;
    current_job = NULL;
    previous_job = NULL;
}

// Сохраняем pid процессов отделяемого задания для последующего waitpid
int disown_job_processes(Job *job) {
    if (job == NULL) {
        return -1;
    }

    DisownedProc *new_procs = NULL;
    // записываем процессы отделяемого задания в список единый
    for (ProcNode *proc = job->proc_list; proc != NULL; proc = proc->next) {
        // если процесс уже завершён - добавлять его не надо
        if (proc->state == PROC_DONE) {
            continue;
        }

        DisownedProc *new_proc = malloc(sizeof(DisownedProc));
        if (new_proc == NULL) {
            perror("malloc");
            while (new_procs != NULL) {
                DisownedProc *next = new_procs->next;
                free(new_procs);
                new_procs = next;
            }
            return -1;
        }
        new_proc->pid = proc->pid;
        new_proc->next = new_procs;
        new_procs = new_proc;
    }

    // прикрепляем этот список в список открепленных
    if (new_procs != NULL) {
        if (disowned_procs == NULL) {
            disowned_procs = new_procs;
        } else {
            DisownedProc *tail = disowned_procs;

            while (tail->next != NULL) {
                tail = tail->next;
            }

            tail->next = new_procs;
        }
    }
    return 0;
}

// ждём завершившиеся процессы отделённых заданий
void update_disowned_processes(void) {
    DisownedProc *prev = NULL;
    DisownedProc *cur = disowned_procs;
    while (cur != NULL) {
        // ждем процесс
        int status;
        pid_t pid;
        do {
            pid = waitpid(cur->pid, &status, WNOHANG);
        } while (pid < 0 && errno == EINTR);
        if ((pid > 0 && (WIFEXITED(status) || WIFSIGNALED(status))) ||
            (pid < 0 && errno == ECHILD)) {
            // процесс завершился сам или по сигналу, либо был завершён до
            DisownedProc *next = cur->next;
            // сдвигаем прек либо некст прева
            if (prev == NULL) {
                disowned_procs = next;
            } else {
                prev->next = next;
            }
            free(cur);
            cur = next;
        } else {
            // процесс не завершился - проверяем остальные
            prev = cur;
            cur = cur->next;
        }
    }
}

// добавляем задание в таблицу
int add_job(pid_t pgid, const char *command, pid_t pids[], int len) {
    int id = next_job_id++;

    Job *new = make_job(id, pgid, pids, len, command);

    if (job_table.head == NULL) {
        job_table.head = new;
        job_table.tail = new;
    } else {
        new->prev = job_table.tail;
        job_table.tail->next = new;
        job_table.tail = new;
    }

    ++(job_table.size);

    update_job_pointers();

    return new->id;
}

// удаляем задание по указателю за постоянное время
void remove_job(Job *job) {
    if (job == NULL) {
        return;
    }

    if (job->prev != NULL) {
        job->prev->next = job->next;
    } else {
        job_table.head = job->next;
    }

    if (job->next != NULL) {
        job->next->prev = job->prev;
    } else {
        job_table.tail = job->prev;
    }

    free_job(job);
    --job_table.size;

    update_job_pointers();
}

// обновляем текущее и предыдущее задания(%+ и %-)
void update_job_pointers(void) {
    Job *new_cur = NULL;
    Job *new_prev = NULL;

    Job *cur = job_table.head;
    while (cur != NULL) {
        if (cur->state != JOB_DONE) {
            new_prev = new_cur;
            new_cur = cur;
        }
        cur = cur->next;
    }
    current_job = new_cur;
    previous_job = new_prev;
}

// поиск задания по номеру
Job *find_job_by_id(int id) {
    Job *cur = job_table.head;
    while (cur != NULL && cur->id != id) {
        cur = cur->next;
    }
    return cur;
}

// поиск по %id
Job *find_job_by_spec(char *spec) {
    if (spec == NULL) {
        return get_cur_job();
    }
    if (spec[0] == '%') {
        ++spec;
    }
    if (*spec == '+' || *spec == '\0') {
        return get_cur_job();
    } else if (*spec == '-') {
        return get_prev_job();
    }
    int id = atoi(spec);
    return find_job_by_id(id);
}

// получить текущее задание (%+)
Job *get_cur_job(void) {
    if (current_job == NULL || current_job->state == JOB_DONE) {
        update_job_pointers();
    }
    return current_job;
}

// получить предыдущее задание (%-)
Job *get_prev_job(void) {
    if (previous_job == NULL || previous_job->state == JOB_DONE) {
        update_job_pointers();
    }
    return previous_job;
}

void update_job_proc_list(Job *j) {
    int status;
    ProcNode *proc = j->proc_list;
    // Ждём процессы задания и обновляем их статус
    while (proc != NULL) {
        if (proc->state == PROC_DONE) {
            proc = proc->next;
            continue;
        }

        pid_t pid;
        do {
            pid = waitpid(proc->pid, &status, WNOHANG | WUNTRACED | WCONTINUED);
        } while (pid == -1 && errno == EINTR);

        if (pid > 0) {
            if (WIFSTOPPED(status)) {
                proc->state = PROC_STOPPED;
            } else if (WIFCONTINUED(status)) {
                proc->state = PROC_RUNNING;
            } else if (WIFEXITED(status) || WIFSIGNALED(status)) {
                proc->state = PROC_DONE;
            }
        } else if (pid == -1 && errno == ECHILD) {
            proc->state = PROC_DONE;
        }

        proc = proc->next;
    }

    j->state = calc_job_state(j);
}

// обновляем таблицу, обновляя состояния и удаляя завершившиеся задания
void update_jobs(void) {
    Job *cur = job_table.head;
    while (cur != NULL) {
        Job *next = cur->next;
        // обновляем состояния процессов задания
        if (cur->state != JOB_DONE) {
            update_job_proc_list(cur);
        }
        // если задание закончилось - удаляем
        if (cur->state == JOB_DONE) {
            remove_job(cur);
        }
        cur = next;
    }

    // обновляем отделённые процессы и текущее и предыдущее задания
    update_disowned_processes();
    update_job_pointers();
}

// Есть ли активные задания
int has_active_jobs(void) {
    Job *cur = job_table.head;
    while (cur != NULL) {
        if (cur->state != JOB_DONE) {
            return 1;
        }
        cur = cur->next;
    }
    return 0;
}

// добавляем остановленное задание таблицу
void record_stopped_job(pid_t pgid, const char *cmd_line, pid_t *pids, int count,
                        ProcState *proc_states) {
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
        job->state = calc_job_state(job);
        update_job_pointers();
        printf("\n[%d]+  Stopped\t\t%s\n", job->id, job->command);
    }
}

// остановленным процессам ставим состояние RUNNING
void set_procs_running(Job *j) {
    if (j == NULL) {
        return;
    }

    for (ProcNode *proc = j->proc_list; proc != NULL; proc = proc->next) {
        if (proc->state == PROC_STOPPED) {
            proc->state = PROC_RUNNING;
        }
    }

    j->state = calc_job_state(j);
}

// устанавиливаем процессу состояние по пиду
void set_proc_state_by_pid(pid_t pid, ProcState st) {
    for (Job *j = job_table.head; j != NULL; j = j->next) {
        for (ProcNode *proc = j->proc_list; proc != NULL; proc = proc->next) {
            if (proc->pid == pid) {
                proc->state = st;
                j->state = calc_job_state(j);
                return;
            }
        }
    }
}

int has_stopped_procs(Job *j) {
    for (ProcNode *proc = j->proc_list; proc != NULL; proc = proc->next) {
        if (proc->state == PROC_STOPPED) {
            return 1;
        }
    }
    return 0;
}
