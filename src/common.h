#include <stdbool.h>
#include <string.h>

#define TEAM_PREFIX "T9"

typedef struct {
    int job_id;
    int worker_id;
} WorkerJobPair;

#define MAX_LINE 1024

#define MAX_OUTPUT (64 * 1024)

#define FMT_SUBMIT "SUBMIT %s %d %d\n"
#define FMT_STATUS "STATUS %s\n"
#define FMT_CANCEL "CANCEL %s\n"
#define FMT_FETCH "FETCH %s\n"

bool validate_submit(int timeout, int priority) {
    if(timeout < 0 || priority < 0 || priority > 9) return false;
    return true;
}