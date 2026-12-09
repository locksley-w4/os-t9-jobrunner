/* Scheduler API (Isfandiyor): queue jobs, register/remove workers, account
 * for each worker's K slots, and return the next job/worker pair according
 * to the selected scheduling policy.
 */
#ifndef SHED_H
#define SHED_H
#include "common.h"

// TODO(Isfandiyor) -- full implementation of job queue and dispatcher that chooses workers
// implement requested interfaces and add whatever you need
// call pthread_cond_signal every time 

// adds job to queue, get job details from jobs table
// increment queued_jobs, protect with locks where needed
void shed_enqueue(const char id_out[JOB_ID_LEN]);

// returns pair of next job to be run and on which worker
// wait on no jobs or no free workers with cond var
WorkerJobPair shed_next();

// adds a new worker and set capacity, add to free workers counter
void shed_worker_add(int worker_fd, int capacity);

// increment available slots, increment free workers counter
void shed_worker_job_finished(int worker_fd);

// removes the worker, remove worker's free workers' count from free_workers
void shed_worker_remove(int worker_fd);


#endif
