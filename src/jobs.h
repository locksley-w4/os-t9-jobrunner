/* Job table and durability API (Feruzbek): define job state/records and the
 * synchronized create, lookup, update, result, and recovery operations used
 * by server and scheduler. Persist submissions and state changes via journal.
 */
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

// Reads jobs.log at startup, restores jobs, and requeues interrupted RUNNING jobs.
// Server will call once before accepting clients; returns 0 on success, or -1 on failure.
int jobs_recover(void);

// Creates a job and journals it before returning its unique ID in id_out.
// Returns 0 on success, or -1 on failure.
int jobs_create(const char* command, int timeout, int priority, char id_out[JOB_ID_LEN]);

// returns a pointer to the job with the given ID, NULL if not found
Job* jobs_find(const char job_id[JOB_ID_LEN]);

// Journals a state change before applying it; returns 0 or -1 if journaling fails.
int jobs_set_state(const char job_id[JOB_ID_LEN], JobState state);

// Saves output before journaling and applying the completed result; returns 0 or -1.
int jobs_set_result(const char job_id[JOB_ID_LEN], JobState state, int code,
    const char* output, int output_len);

// checks whether a job exists
int jobs_exists(const char job_id[JOB_ID_LEN]);

// returns the current state of a job
JobState jobs_get_state(const char job_id[JOB_ID_LEN]);

// returns job's priority, -1 on error/nonexisting job
int get_job_priority(const char job_id[JOB_ID_LEN]);

#endif
