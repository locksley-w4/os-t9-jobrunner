#include "shed.h"

pthread_mutex_t shed_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t shed_cond = PTHREAD_COND_INITIALIZER;
int free_workers, queued_jobs;


WorkerJobPair shed_next(void) {
    WorkerJobPair result;
    pthread_mutex_lock(&shed_lock);
    while (queued_jobs == 0 || free_workers == 0) {
        pthread_cond_wait(&shed_cond, &shed_lock); // waits for free worker without holding the lock
    }

    // 1. Pop next job from queue (queued_jobs--)
    // 2. Pick a worker with free_slots > 0
    // 3. Decrement that worker's free_slots AND free_workers right here

    pthread_mutex_unlock(&shed_lock);
    return result;
}