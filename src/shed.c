/* Scheduler and policy (Isfandiyor): implement the queued-job structure,
 * chosen non-FIFO policy, worker slot accounting, and blocking dispatch. Keep
 * queue/worker state synchronized and wake dispatch when either becomes ready.
 */
#include "shed.h"
#include "jobs.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <errno.h>

#define AGING_SECONDS 5

typedef struct QueuedJob {
    char job_id[JOB_ID_LEN];
    time_t enqueued_at;
    struct QueuedJob *next;
} QueuedJob;

typedef struct WorkerNode {
    int worker_fd;
    int capacity;
    int free_slots;
    struct WorkerNode *next;
} WorkerNode;

pthread_mutex_t shed_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t shed_cond = PTHREAD_COND_INITIALIZER;
int free_workers = 0, queued_jobs = 0;

static QueuedJob *queue_head = NULL;
static QueuedJob *queue_tail = NULL;
static WorkerNode *worker_head = NULL;

void shed_enqueue(const char id_out[JOB_ID_LEN]) {
    QueuedJob *node = malloc(sizeof(QueuedJob));
    if (!node) return;

    strncpy(node->job_id, id_out, JOB_ID_LEN - 1);
    node->job_id[JOB_ID_LEN - 1] = '\0';
    node->enqueued_at = time(NULL);
    node->next = NULL;

    pthread_mutex_lock(&shed_lock);
    if (queue_tail) {
        queue_tail->next = node;
        queue_tail = node;
    } else {
        queue_head = queue_tail = node;
    }
    queued_jobs++;
    pthread_cond_signal(&shed_cond);
    pthread_mutex_unlock(&shed_lock);
}

void shed_worker_add(int worker_fd, int capacity) {
    if (capacity <= 0 ) return;

    WorkerNode *w = malloc(sizeof(WorkerNode));
    if (!w) return;

    w->worker_fd = worker_fd;
    w->capacity = capacity;
    w->free_slots = capacity;

    pthread_mutex_lock(&shed_lock);
    w->next = worker_head;
    worker_head = w;
    free_workers += capacity;
    pthread_cond_signal(&shed_cond);
    pthread_mutex_unlock(&shed_lock);
}

void shed_worker_job_finished(int worker_fd) {
    pthread_mutex_lock(&shed_lock);
    for (WorkerNode *w = worker_head; w != NULL; w = w->next) {
        if (w->worker_fd == worker_fd) {
            if (w->free_slots < w->capacity) {
                w->free_slots++;
                free_workers++;
                pthread_cond_signal(&shed_cond);
            }
            break;
        }
    }
    pthread_mutex_unlock(&shed_lock);

}
void shed_worker_remove(int worker_fd) {
    pthread_mutex_lock(&shed_lock);
    WorkerNode *prev = NULL;
    WorkerNode * curr = worker_head;
    while (curr != NULL) {
        if (curr->worker_fd == worker_fd) {
            free_workers -= curr->free_slots;
            if (prev) {
                prev->next = curr->next;
            } else {
                worker_head = curr->next;
            }
            free(curr);
            break;
        }
        prev = curr;
        curr = curr->next;
    }
    pthread_mutex_unlock(&shed_lock);

}


WorkerJobPair shed_next(void) {
    WorkerJobPair result;
    memset(&result, 0, sizeof(result));

    pthread_mutex_lock(&shed_lock);
    while(1) {
        while (queued_jobs == 0 || free_workers == 0) {
            struct timespec deadline;
            clock_gettime(CLOCK_REALTIME, &deadline);
            deadline.tv_sec++;
            int wait_result = pthread_cond_timedwait(&shed_cond, &shed_lock, &deadline);
            if (wait_result == ETIMEDOUT) {
                pthread_mutex_unlock(&shed_lock);
                return result;
            }
        }

        time_t now = time(NULL);
        QueuedJob *best = NULL;
        QueuedJob *best_prev = NULL;
        long best_eff_prio = -1;

        QueuedJob *prev = NULL;
        QueuedJob *curr = queue_head;
        while (curr != NULL) {
            // Skip jobs that were cancelled while waiting in the queue
            if (jobs_get_state(curr->job_id) != QUEUED) {
                if (prev) {
                    prev->next = curr->next;
                } else {
                    queue_head = curr->next;
                }
                if (curr == queue_tail) {
                    queue_tail = prev;
                }
                QueuedJob *to_free = curr;
                curr = curr->next;
                free(to_free);
                queued_jobs--;
                continue;
            }

            int base_prio = get_job_priority(curr->job_id);
            if (base_prio < 0) base_prio = 0;

            long wait_secs = (long)(now - curr->enqueued_at);
            if (wait_secs < 0) wait_secs = 0;

            long eff_prio = base_prio + (wait_secs / AGING_SECONDS);

            // Strict '>' keeps the older job on ties (FIFO tie-breaker)
            if (best == NULL || eff_prio > best_eff_prio) {
                best = curr;
                best_prev = prev;
                best_eff_prio = eff_prio;
            }

            prev = curr;
            curr = curr->next;
        }

        // If all queued jobs were cancelled, go back to waiting
        if (best == NULL) {
            continue;
        }

        // Unlink 'best' from the queue
        if (best_prev) {
            best_prev->next = best->next;
        } else {
            queue_head = best->next;
        }
        if (best == queue_tail) {
            queue_tail = best_prev;
        }
        queued_jobs--;

        // Pick a worker with free_slots > 0
        WorkerNode *chosen = NULL;
        for (WorkerNode *w = worker_head; w != NULL; w = w->next) {
            if (w->free_slots > 0) {
                chosen = w;
                break;
            }
        }

        chosen->free_slots--;
        free_workers--;

        strncpy(result.job_id, best->job_id, JOB_ID_LEN - 1);
        result.job_id[JOB_ID_LEN - 1] = '\0';
        result.worker_fd = chosen->worker_fd;

        free(best);
        break;
    }

    pthread_mutex_unlock(&shed_lock);
    return result;
}
