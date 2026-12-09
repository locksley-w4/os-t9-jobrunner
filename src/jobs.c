/* Job table and state transitions (Feruzbek): synchronized job storage,
 * sequential T9-N ID allocation, and centralized state/result updates.
 */
#include "jobs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

pthread_mutex_t jobs_lock = PTHREAD_MUTEX_INITIALIZER;

static Job **job_table = NULL;
static int job_count = 0;
static int job_cap = 0;
static int next_job_num = 1;

static int is_terminal(JobState s)
{
    return s == DONE || s == TIMEOUT || s == SIGNAL || s == CANCELLED;
}

static Job *find_job_locked(const char *job_id)
{
    if (job_id == NULL)
        return NULL;
    for (int i = 0; i < job_count; i++) {
        if (strcmp(job_table[i]->id, job_id) == 0)
            return job_table[i];
    }
    return NULL;
}

static Job *add_job_locked(const char *id, const char *command, int timeout, int priority)
{
    if (job_count == job_cap) {
        int new_cap = (job_cap == 0) ? 64 : job_cap * 2;
        Job **tmp = realloc(job_table, (size_t)new_cap * sizeof(*job_table));
        if (tmp == NULL)
            return NULL;
        job_table = tmp;
        job_cap = new_cap;
    }

    Job *j = calloc(1, sizeof(*j));
    if (j == NULL)
        return NULL;

    pthread_mutex_init(&j->lock, NULL);
    snprintf(j->id, sizeof(j->id), "%s", id);
    snprintf(j->command, sizeof(j->command), "%s", command);
    j->timeout = timeout;
    j->priority = priority;
    j->state = QUEUED;
    j->worker_fd = -1;

    job_table[job_count++] = j;
    return j;
}

int jobs_recover(void)
{
    return 0;
}

int jobs_create(const char *command, int timeout, int priority, char id_out[JOB_ID_LEN])
{
    if (command == NULL || command[0] == '\0' || strchr(command, '\n') != NULL)
        return -1;
    if (strlen(command) >= MAX_LINE || timeout < 1 || priority < 0 || priority > 9)
        return -1;

    pthread_mutex_lock(&jobs_lock);

    char new_id[JOB_ID_LEN];
    int id_len = snprintf(new_id, sizeof(new_id), "%s-%d", TEAM_PREFIX, next_job_num);
    if (id_len < 0 || id_len >= (int)sizeof(new_id)) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }

    if (add_job_locked(new_id, command, timeout, priority) == NULL) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }
    next_job_num++;

    if (id_out != NULL)
        snprintf(id_out, JOB_ID_LEN, "%s", new_id);

    pthread_mutex_unlock(&jobs_lock);
    return 0;
}

Job *jobs_find(const char job_id[JOB_ID_LEN])
{
    pthread_mutex_lock(&jobs_lock);
    Job *j = find_job_locked(job_id);
    pthread_mutex_unlock(&jobs_lock);
    return j;
}

int jobs_set_state(const char job_id[JOB_ID_LEN], JobState state)
{
    if (state == UNKNOWN)
        return -1;

    pthread_mutex_lock(&jobs_lock);
    Job *j = find_job_locked(job_id);
    if (j == NULL) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }

    pthread_mutex_lock(&j->lock);
    if (is_terminal(j->state)) {
        pthread_mutex_unlock(&j->lock);
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }
    j->state = state;
    if (state == QUEUED || is_terminal(state))
        j->worker_fd = -1;
    pthread_mutex_unlock(&j->lock);
    pthread_mutex_unlock(&jobs_lock);
    return 0;
}

int jobs_set_result(const char job_id[JOB_ID_LEN], JobState state, int code,
    const char *output, int output_len)
{
    if (!is_terminal(state))
        return -1;
    if (output == NULL || output_len < 0)
        output_len = 0;
    if (output_len > MAX_OUTPUT)
        output_len = MAX_OUTPUT;

    pthread_mutex_lock(&jobs_lock);
    Job *j = find_job_locked(job_id);
    if (j == NULL) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }

    pthread_mutex_lock(&j->lock);
    if (is_terminal(j->state)) {
        pthread_mutex_unlock(&j->lock);
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }

    j->state = state;
    j->exit_code = code;
    j->output_len = output_len;
    if (output_len > 0)
        memcpy(j->output, output, (size_t)output_len);
    if (output_len < MAX_OUTPUT)
        j->output[output_len] = '\0';
    j->worker_fd = -1;

    pthread_mutex_unlock(&j->lock);
    pthread_mutex_unlock(&jobs_lock);
    return 0;
}

int jobs_set_worker_fd(const char job_id[JOB_ID_LEN], int worker_fd)
{
    pthread_mutex_lock(&jobs_lock);
    Job *j = find_job_locked(job_id);
    if (j == NULL) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }
    pthread_mutex_lock(&j->lock);
    j->worker_fd = worker_fd;
    pthread_mutex_unlock(&j->lock);
    pthread_mutex_unlock(&jobs_lock);
    return 0;
}

int jobs_requeue_by_worker(int worker_fd, char requeued_ids[][JOB_ID_LEN], int max_ids)
{
    if (worker_fd < 0)
        return 0;

    pthread_mutex_lock(&jobs_lock);
    int count = 0;
    for (int i = 0; i < job_count; i++) {
        Job *j = job_table[i];
        pthread_mutex_lock(&j->lock);
        if (j->state == RUNNING && j->worker_fd == worker_fd) {
            j->state = QUEUED;
            j->worker_fd = -1;
            if (requeued_ids != NULL && count < max_ids)
                snprintf(requeued_ids[count], JOB_ID_LEN, "%s", j->id);
            count++;
        }
        pthread_mutex_unlock(&j->lock);
    }
    pthread_mutex_unlock(&jobs_lock);
    return count;
}

int jobs_get_queued_ids(char ids[][JOB_ID_LEN], int max_ids)
{
    if (ids == NULL || max_ids <= 0)
        return 0;

    pthread_mutex_lock(&jobs_lock);
    int count = 0;
    for (int i = 0; i < job_count && count < max_ids; i++) {
        Job *j = job_table[i];
        pthread_mutex_lock(&j->lock);
        if (j->state == QUEUED) {
            snprintf(ids[count], JOB_ID_LEN, "%s", j->id);
            count++;
        }
        pthread_mutex_unlock(&j->lock);
    }
    pthread_mutex_unlock(&jobs_lock);
    return count;
}

int jobs_get_output(const char job_id[JOB_ID_LEN], char *out_buf, int max_len,
    int *out_len, JobState *state_out)
{
    pthread_mutex_lock(&jobs_lock);
    Job *j = find_job_locked(job_id);
    if (j == NULL) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }

    pthread_mutex_lock(&j->lock);
    if (state_out != NULL)
        *state_out = j->state;
    int len = (j->output_len < 0) ? 0 : (j->output_len > MAX_OUTPUT ? MAX_OUTPUT : j->output_len);
    if (out_buf != NULL && max_len > 0) {
        int to_copy = (len < max_len) ? len : max_len;
        if (to_copy > 0)
            memcpy(out_buf, j->output, (size_t)to_copy);
        len = to_copy;
    }
    if (out_len != NULL)
        *out_len = len;
    pthread_mutex_unlock(&j->lock);
    pthread_mutex_unlock(&jobs_lock);
    return 0;
}

void jobs_close_journal(void)
{
}

int jobs_exists(const char job_id[JOB_ID_LEN])
{
    return jobs_find(job_id) != NULL;
}

JobState jobs_get_state(const char job_id[JOB_ID_LEN])
{
    pthread_mutex_lock(&jobs_lock);
    Job *j = find_job_locked(job_id);
    if (j == NULL) {
        pthread_mutex_unlock(&jobs_lock);
        return UNKNOWN;
    }
    pthread_mutex_lock(&j->lock);
    JobState s = j->state;
    pthread_mutex_unlock(&j->lock);
    pthread_mutex_unlock(&jobs_lock);
    return s;
}

int get_job_priority(const char job_id[JOB_ID_LEN])
{
    pthread_mutex_lock(&jobs_lock);
    Job *j = find_job_locked(job_id);
    if (j == NULL) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }
    pthread_mutex_lock(&j->lock);
    int p = j->priority;
    pthread_mutex_unlock(&j->lock);
    pthread_mutex_unlock(&jobs_lock);
    return p;
}
