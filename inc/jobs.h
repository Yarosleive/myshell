#pragma once

#include <unistd.h>
#include <stdlib.h>

#define MAX_JOBS 64

typedef enum {
    PROC_RUNNING,
    PROC_STOPPED,
    PROC_DONE
} ProcState;

typedef enum {
    JOB_RUNNING,
    JOB_STOPPED,
    JOB_DONE
} JobState;

typedef struct ProcNode{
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
    struct Job *next;
} Job;

typedef struct {
    Job *head;
    Job *tail;
    int size;
} Jobs;

static Jobs job_table;
static int next_job_id = 1;
static Job *current_job = NULL;
static Job *previous_job = NULL;

void init_jobs(void);
int add_job(pid_t pgid, char *command, pid_t pids[], int len);
void remove_job_by_id(int id);
Job *find_job_by_id(int id);
Job *find_job_by_spec(char *spec);
Job *get_cur_job(void);
Job *get_prev_job(void);
Job *get_job_by_ind(int index);
void update_jobs(void);
int has_active_jobs(void);
void update_job_pointers(void);
