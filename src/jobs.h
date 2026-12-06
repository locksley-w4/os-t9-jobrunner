#ifndef JOBS_H
#define JOBS_H

#include "common.h"

// TODO(Feruzbek) -- full implementation of job table and state management
// implement requested interfaces and add whatever you need

typedef enum
{
    QUEUED,
    RUNNING,
    DONE, // server assumes no changes after DONE
    TIMEOUT,
    SIGNAL,
    CANCELLED,
    UNKNOWN = -1
} JobState;

typedef struct
{
    pthread_mutex_t lock; // Protects THIS specific job's fields;
    char id[JOB_ID_LEN];
    char command[MAX_LINE];
    int timeout;
    int priority;
    char output[MAX_OUTPUT];
    JobState state;
    int exit_code;
    int worker_fd; // which worker has taken this job
} Job;

// Creates a new job, writes its globally unique ID into id_out, and stores its details.
// Returns 0 on success, or -1 on failure.
int jobs_create(const char* command, int timeout, int priority, char id_out[JOB_ID_LEN]);

// returns a pointer to the job with the given ID, NULL if not found
Job* jobs_find(const char job_id[JOB_ID_LEN]);

// updates the job state through one centralized function
void jobs_set_state(const char job_id[JOB_ID_LEN], JobState state);

// stores the result of a completed job (exit code, output, etc.)
void jobs_set_result(const char job_id[JOB_ID_LEN], JobState state, int code,
    const char* output, int output_len);

// checks whether a job exists
int jobs_exists(const char job_id[JOB_ID_LEN]);

// returns the current state of a job
JobState jobs_get_state(const char job_id[JOB_ID_LEN]);

// returns job's priority, -1 on error/nonexisting job
int get_job_priority(const char job_id[JOB_ID_LEN]);

#endif