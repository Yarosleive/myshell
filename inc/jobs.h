#pragma once

#include <unistd.h>
#include <stdlib.h>

#define MAX_JOBS 64

typedef enum { PROC_RUNNING, PROC_STOPPED, PROC_DONE } ProcState;

typedef enum { JOB_RUNNING, JOB_STOPPED, JOB_DONE } JobState;

typedef struct ProcNode {
    ProcState state;
    pid_t pid;
    struct ProcNode *next;
} ProcNode;

typedef struct Job {
    int id;
    pid_t pgid;
    ProcNode *proc_list;
    int len;
    JobState state;
    char *command;
    struct Job *prev;
    struct Job *next;
} Job;

typedef struct {
    Job *head;
    Job *tail;
    int size;
} Jobs;

typedef struct DisownedProc {
    pid_t pid;
    struct DisownedProc *next;
} DisownedProc;

extern Jobs job_table;
extern int next_job_id;
extern Job *current_job;
extern Job *previous_job;
extern DisownedProc *disowned_procs;

JobState calc_job_state(Job *j);
ProcNode *make_proc_node(pid_t pid);
ProcNode *make_proc_list(pid_t pids[], int len);
void free_proc_list(ProcNode *proc);
Job *make_job(int id, pid_t pgid, pid_t pids[], int len, const char *command);
void free_job(Job *j);

void init_jobs(void);
int add_job(pid_t pgid, const char *command, pid_t pids[], int len);
void remove_job(Job *job);
Job *find_job_by_id(int id);
Job *find_job_by_spec(char *spec);
Job *get_cur_job(void);
Job *get_prev_job(void);
void update_jobs(void);
int has_active_jobs(void);
void update_job_pointers(void);
int disown_job_processes(Job *job);

void record_stopped_job(pid_t pgid, const char *cmd_line, pid_t *pids, int count,
                        ProcState *proc_states);
void set_proc_state_by_pid(pid_t pid, ProcState st);
void set_procs_running(Job *j);
int has_stopped_procs(Job *j);
