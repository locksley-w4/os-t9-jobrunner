/* Shared definitions: team/job IDs, message limits and formats, common job
 * references, and declarations used by client, server, worker, and scheduler.
 */
#ifndef COMMON_H
#define COMMON_H

#include <stdbool.h>
#include <sys/wait.h>
#include "thread.h"
#include <unistd.h>


#define TEAM_PREFIX "T9"
#define JOB_ID_LEN 8

typedef struct {
    char job_id[JOB_ID_LEN];
    int worker_fd;
} WorkerJobPair;

#define MAX_LINE 1024

#define MAX_OUTPUT (64 * 1024)

#define FMT_SUBMIT "SUBMIT \"%s\" %d %d\n"
#define FMT_STATUS "STATUS %s\n"
#define FMT_CANCEL "CANCEL %s\n"
#define FMT_FETCH "FETCH %s\n"

#define FMT_WORKER_JOB "JOB %s %d %d %s\n"

bool validate_submit(int timeout, int priority);

// Sends all 'len' bytes. Returns 0 on success, -1 on error.
int write_all(int fd, const char *buf, int len);

// Reads all 'len' bytes. Returns 0 on success, -1 on error.
int read_all(int fd, char *buf, int len);

#endif
