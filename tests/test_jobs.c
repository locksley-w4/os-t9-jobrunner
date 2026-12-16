/* Standalone unit tests for job table, journaling, and crash recovery. */
#include "../src/jobs.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void cleanup_files(void)
{
    unlink("jobs.log");
    unlink("out/T9-1");
    unlink("out/T9-2");
    unlink("out/T9-3");
    unlink("out/T9-4");
    rmdir("out");
}

int main(void)
{
    cleanup_files();

    assert(jobs_recover() == 0);

    char id1[JOB_ID_LEN], id2[JOB_ID_LEN], id3[JOB_ID_LEN], id4[JOB_ID_LEN];
    assert(jobs_create("echo a", 10, 0, id1) == 0);
    assert(strcmp(id1, "T9-1") == 0);
    assert(jobs_create("sleep 4", 20, 5, id2) == 0);
    assert(strcmp(id2, "T9-2") == 0);
    assert(jobs_create("echo c", 10, 1, id3) == 0);
    assert(strcmp(id3, "T9-3") == 0);

    assert(jobs_get_state(id1) == QUEUED);
    assert(get_job_priority(id2) == 5);
    char missing_id[JOB_ID_LEN] = "T9-999";
    assert(jobs_exists(missing_id) == 0);

    /* Job 1 finishes with output */
    assert(jobs_set_state(id1, RUNNING) == 0);
    assert(jobs_set_result(id1, DONE, 0, "a\n", 2) == 0);
    assert(jobs_get_state(id1) == DONE);
    assert(jobs_set_state(id1, CANCELLED) == -1);

    /* Job 2 stays RUNNING to simulate crash mid-job */
    assert(jobs_set_worker_fd(id2, 42) == 0);
    assert(jobs_set_state(id2, RUNNING) == 0);
    assert(jobs_get_state(id2) == RUNNING);

    jobs_close_journal();

    /* Append a torn line without '\n' to simulate crash mid-write */
    int fd = open("jobs.log", O_WRONLY | O_APPEND);
    assert(fd >= 0);
    assert(write(fd, "SUBMIT T9-4 10 0 echo broken", 28) == 28);
    close(fd);

    /* Restart / recover */
    assert(jobs_recover() == 0);

    /* T9-1 keeps DONE 0 and output */
    char out[MAX_OUTPUT];
    int out_len = 0;
    JobState st = UNKNOWN;
    assert(jobs_get_output(id1, out, sizeof(out), &out_len, &st) == 0);
    assert(st == DONE);
    assert(out_len == 2);
    assert(memcmp(out, "a\n", 2) == 0);

    /* T9-2 (was RUNNING) goes back to QUEUED */
    assert(jobs_get_state(id2) == QUEUED);
    /* T9-3 (was QUEUED) remains QUEUED */
    assert(jobs_get_state(id3) == QUEUED);
    /* Torn T9-4 was dropped */
    char torn_id[JOB_ID_LEN] = "T9-4";
    assert(jobs_exists(torn_id) == 0);

    char qids[16][JOB_ID_LEN];
    int qn = jobs_get_queued_ids(qids, 16);
    assert(qn == 2);

    /* Next job gets T9-4 (monotonic IDs) */
    assert(jobs_create("echo d", 10, 0, id4) == 0);
    assert(strcmp(id4, "T9-4") == 0);

    /* Requeue by worker_fd test */
    assert(jobs_set_worker_fd(id3, 77) == 0);
    assert(jobs_set_state(id3, RUNNING) == 0);
    char rq[8][JOB_ID_LEN];
    assert(jobs_requeue_by_worker(77, rq, 8) == 1);
    assert(strcmp(rq[0], id3) == 0);
    assert(jobs_get_state(id3) == QUEUED);

    jobs_close_journal();
    cleanup_files();

    printf("test_jobs: all checks passed\n");
    return 0;
}
