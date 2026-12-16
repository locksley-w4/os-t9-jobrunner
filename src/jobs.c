/* Job table and durability (Feruzbek): implement synchronized job records,
 * centralized state/result updates, ID allocation, journal serialization and
 * replay. Append each change before applying it; keep completed output in
 * per-job files so fetch still works after a server restart.
 */
#include "jobs.h"
#include "journal.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define JOURNAL_PATH "jobs.log"
#define OUT_DIR "out"

pthread_mutex_t jobs_lock = PTHREAD_MUTEX_INITIALIZER;

static Job **job_table = NULL;
static int job_count = 0;
static int job_cap = 0;
static int next_job_num = 1;
static int jfd = -1;

/* --- state and job table helpers --- */

static int is_terminal(JobState s)
{
    return s == DONE || s == TIMEOUT || s == SIGNAL || s == CANCELLED;
}

static const char *state_to_str(JobState s)
{
    switch (s) {
    case QUEUED:    return "QUEUED";
    case RUNNING:   return "RUNNING";
    case DONE:      return "DONE";
    case TIMEOUT:   return "TIMEOUT";
    case SIGNAL:    return "SIGNAL";
    case CANCELLED: return "CANCELLED";
    default:        return "UNKNOWN";
    }
}

static JobState str_to_state(const char *s)
{
    if (strcmp(s, "QUEUED") == 0)    return QUEUED;
    if (strcmp(s, "RUNNING") == 0)   return RUNNING;
    if (strcmp(s, "DONE") == 0)      return DONE;
    if (strcmp(s, "TIMEOUT") == 0)   return TIMEOUT;
    if (strcmp(s, "SIGNAL") == 0)    return SIGNAL;
    if (strcmp(s, "CANCELLED") == 0) return CANCELLED;
    return UNKNOWN;
}

static int parse_job_num(const char *id)
{
    size_t prefix_len = strlen(TEAM_PREFIX);
    if (strncmp(id, TEAM_PREFIX, prefix_len) != 0 || id[prefix_len] != '-')
        return -1;
    char *end = NULL;
    long v = strtol(id + prefix_len + 1, &end, 10);
    if (end == id + prefix_len + 1 || *end != '\0' || v <= 0)
        return -1;
    return (int)v;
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

/* --- output file helpers --- */

static int save_output_file(const char *job_id, const char *output, int output_len)
{
    if (mkdir(OUT_DIR, 0755) == -1 && errno != EEXIST)
        return -1;

    char path[128];
    snprintf(path, sizeof(path), "%s/%s", OUT_DIR, job_id);

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;

    if (output_len > 0 && write_all(fd, output, output_len) != 0) {
        close(fd);
        return -1;
    }
    if (fsync(fd) == -1) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

static void load_output_file(Job *j)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", OUT_DIR, j->id);

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        j->output_len = 0;
        j->output[0] = '\0';
        return;
    }

    int total = 0;
    while (total < MAX_OUTPUT) {
        ssize_t n = read(fd, j->output + total, (size_t)(MAX_OUTPUT - total));
        if (n <= 0)
            break;
        total += (int)n;
    }
    close(fd);

    j->output_len = total;
    if (total < MAX_OUTPUT)
        j->output[total] = '\0';
}

/* --- journal and recovery --- */

static int ensure_journal_locked(void)
{
    if (jfd >= 0)
        return 0;
    jfd = journal_open(JOURNAL_PATH);
    return (jfd >= 0) ? 0 : -1;
}

static int journal_state_locked(const char *job_id, JobState state, int code)
{
    if (ensure_journal_locked() != 0)
        return -1;
    char line[JOURNAL_LINE];
    int n = snprintf(line, sizeof(line), "STATE %s %s %d", job_id, state_to_str(state), code);
    if (n <= 0 || n >= (int)sizeof(line))
        return -1;
    return journal_append(jfd, line);
}

static void apply_line_locked(const char *line)
{
    if (strncmp(line, "SUBMIT ", 7) == 0) {
        char id[JOB_ID_LEN];
        int timeout = 0, priority = 0, offset = 0;
        if (sscanf(line, "SUBMIT %7s %d %d%n", id, &timeout, &priority, &offset) < 3 || offset <= 0)
            return;
        if (line[offset] == ' ')
            offset++;

        if (find_job_locked(id) == NULL)
            add_job_locked(id, line + offset, timeout, priority);

        int num = parse_job_num(id);
        if (num >= next_job_num)
            next_job_num = num + 1;
        return;
    }

    if (strncmp(line, "STATE ", 6) == 0) {
        char id[JOB_ID_LEN], st_str[32];
        int code = 0;
        int fields = sscanf(line, "STATE %7s %31s %d", id, st_str, &code);
        if (fields < 2)
            return;

        Job *j = find_job_locked(id);
        JobState st = str_to_state(st_str);
        if (j == NULL || st == UNKNOWN)
            return;

        pthread_mutex_lock(&j->lock);
        j->state = st;
        if (fields == 3)
            j->exit_code = code;
        if (st == QUEUED || is_terminal(st))
            j->worker_fd = -1;
        pthread_mutex_unlock(&j->lock);
    }
}

int jobs_recover(void)
{
    pthread_mutex_lock(&jobs_lock);

    if (jfd >= 0) {
        close(jfd);
        jfd = -1;
    }
    for (int i = 0; i < job_count; i++) {
        pthread_mutex_destroy(&job_table[i]->lock);
        free(job_table[i]);
    }
    free(job_table);
    job_table = NULL;
    job_count = 0;
    job_cap = 0;
    next_job_num = 1;

    int r = journal_read_open(JOURNAL_PATH);
    if (r >= 0) {
        char line[JOURNAL_LINE];
        while (journal_next(r, line, sizeof(line)) == 1)
            apply_line_locked(line);
        journal_read_close(r);
    }

    for (int i = 0; i < job_count; i++) {
        Job *j = job_table[i];
        pthread_mutex_lock(&j->lock);
        if (j->state == RUNNING) {
            j->state = QUEUED;
            j->worker_fd = -1;
        } else if (is_terminal(j->state)) {
            load_output_file(j);
        }
        pthread_mutex_unlock(&j->lock);
    }

    jfd = journal_open(JOURNAL_PATH);
    int rc = (jfd >= 0) ? 0 : -1;

    pthread_mutex_unlock(&jobs_lock);
    return rc;
}

void jobs_close_journal(void)
{
    pthread_mutex_lock(&jobs_lock);
    if (jfd >= 0) {
        close(jfd);
        jfd = -1;
    }
    pthread_mutex_unlock(&jobs_lock);
}

/* --- public api --- */

int jobs_create(const char *command, int timeout, int priority, char id_out[JOB_ID_LEN])
{
    if (command == NULL || command[0] == '\0' || strchr(command, '\n') != NULL)
        return -1;
    if (strlen(command) >= MAX_LINE || timeout < 1 || priority < 0 || priority > 9)
        return -1;

    pthread_mutex_lock(&jobs_lock);
    if (ensure_journal_locked() != 0) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }

    char new_id[JOB_ID_LEN];
    int id_len = snprintf(new_id, sizeof(new_id), "%s-%d", TEAM_PREFIX, next_job_num);
    if (id_len < 0 || id_len >= (int)sizeof(new_id)) {
        pthread_mutex_unlock(&jobs_lock);
        return -1;
    }

    char line[JOURNAL_LINE];
    int n = snprintf(line, sizeof(line), "SUBMIT %s %d %d %s", new_id, timeout, priority, command);
    if (n <= 0 || n >= (int)sizeof(line) || journal_append(jfd, line) != 0) {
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
    int rc = 0;
    if (is_terminal(j->state)) {
        rc = -1;
    } else if (j->state != state) {
        int code = (state == CANCELLED) ? 0 : j->exit_code;
        if (journal_state_locked(j->id, state, code) != 0) {
            rc = -1;
        } else {
            j->state = state;
            if (state == QUEUED || is_terminal(state))
                j->worker_fd = -1;
        }
    }
    pthread_mutex_unlock(&j->lock);
    pthread_mutex_unlock(&jobs_lock);
    return rc;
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
    int rc = -1;
    if (!is_terminal(j->state) &&
        save_output_file(j->id, output ? output : "", output_len) == 0 &&
        journal_state_locked(j->id, state, code) == 0) {
        j->state = state;
        j->exit_code = code;
        j->output_len = output_len;
        if (output_len > 0)
            memcpy(j->output, output, (size_t)output_len);
        if (output_len < MAX_OUTPUT)
            j->output[output_len] = '\0';
        j->worker_fd = -1;
        rc = 0;
    }
    pthread_mutex_unlock(&j->lock);
    pthread_mutex_unlock(&jobs_lock);
    return rc;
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
        if (j->state == RUNNING && j->worker_fd == worker_fd &&
            journal_state_locked(j->id, QUEUED, 0) == 0) {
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
