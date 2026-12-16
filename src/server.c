/* Server integration (Asadbek, with Scheduler and Durability): accept and
 * serve concurrent clients, validate requests, manage worker connections,
 * dispatch jobs, process worker reports/cancels, and shut down cleanly.
 * Startup must replay jobs.log before listening; every acknowledged job
 * change must be journaled by the jobs layer before the reply is sent.
 */
#include "shed.h"
#include "jobs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <stdbool.h>
#include "net.h"

#define USAGE_ERROR_MSG "Invalid usage.\nFollow the format: %s <server-port>\n"

#define POOL 8
#define MAX_RECOVERED_QUEUE 4096

static volatile sig_atomic_t shutting_down = 0;

static void handle_sigterm(int sig)
{
    (void)sig;
    shutting_down = 1;
}

void serve(int L);
int handle_submit(int c, const char req_buf[]);
int handle_status(int c, const char req_buf[]);
int handle_cancel(int c, const char req_buf[]);
int handle_fetch(int c, const char req_buf[]);

// worker keeps one TCP connection open for its whole lifetime
void serve_worker(int fd);

int main(int argc, char* argv[])
{
    struct sigaction sa_pipe;
    sa_pipe.sa_handler = SIG_IGN;
    sigemptyset(&sa_pipe.sa_mask);
    sa_pipe.sa_flags = SA_RESTART;
    sigaction(SIGPIPE, &sa_pipe, NULL);

    struct sigaction sa_term;
    sa_term.sa_handler = handle_sigterm;
    sigemptyset(&sa_term.sa_mask);
    sa_term.sa_flags = 0;
    sigaction(SIGTERM, &sa_term, NULL);
    sigaction(SIGINT, &sa_term, NULL);

    if (argc < 2) {
        printf(USAGE_ERROR_MSG, argv[0]);
        return 1;
    }

    if (jobs_recover() != 0) {
        fprintf(stderr, "server: failed to recover jobs journal\n");
        return 1;
    }

    int port = atoi(argv[1]);
    int L = server_listen(port);
    printf("server: listening on port %d\n", port);
    fflush(stdout);

    char recovered_ids[MAX_RECOVERED_QUEUE][JOB_ID_LEN];
    int recovered_count = jobs_get_queued_ids(recovered_ids, MAX_RECOVERED_QUEUE);
    for (int i = 0; i < recovered_count; i++) {
        shed_enqueue(recovered_ids[i]);
    }

    for (int i = 0; i < POOL; i++) {
        pthread_detach(thread_start(serve, L));
    }

    while (!shutting_down) {
        WorkerJobPair p = shed_next();
        if (shutting_down)
            break;
        if (p.job_id[0] == '\0')
            continue;

        Job* j = jobs_find(p.job_id);
        if (j == NULL)
            continue;

        char message[MAX_LINE + 64];
        pthread_mutex_lock(&j->lock);
        if (j->state != QUEUED) {
            pthread_mutex_unlock(&j->lock);
            continue;
        }
        snprintf(message, sizeof(message), FMT_WORKER_JOB, p.job_id, j->timeout, j->priority, j->command);
        pthread_mutex_unlock(&j->lock);

        if (jobs_set_worker_fd(p.job_id, p.worker_fd) != 0 ||
            jobs_set_state(p.job_id, RUNNING) != 0) {
            continue;
        }

        if (write_all(p.worker_fd, message, strlen(message)) != 0) {
            if (jobs_set_state(p.job_id, QUEUED) == 0) {
                shed_worker_job_finished(p.worker_fd);
                shed_enqueue(p.job_id);
            }
            continue;
        }
    }

    printf("server: shutting down\n");
    fflush(stdout);
    shutdown(L, SHUT_RDWR);
    close(L);
    jobs_close_journal();
    return 0;
}

void serve_worker(int fd)
{
    char line[MAX_LINE];
    while (!shutting_down) {
        int n = read_line(fd, line, sizeof(line));
        if (n <= 0 || strcmp(line, "BYE") == 0)
            break;

        char id[JOB_ID_LEN], state[32];
        int code, length;
        if (sscanf(line, "REPORT %7s %31s %d %d", id, state, &code, &length) == 4 &&
            length >= 0 && length <= MAX_OUTPUT) {
            char *output = malloc((size_t)length + 1);
            if (output == NULL || read_all(fd, output, length) != 0) {
                free(output);
                break;
            }
            JobState result = UNKNOWN;
            if (strcmp(state, "DONE") == 0) result = DONE;
            else if (strcmp(state, "TIMEOUT") == 0) result = TIMEOUT;
            else if (strcmp(state, "SIGNAL") == 0) result = SIGNAL;
            else if (strcmp(state, "CANCELLED") == 0) result = CANCELLED;
            if (result != UNKNOWN)
                jobs_set_result(id, result, code, output, length);
            free(output);
            shed_worker_job_finished(fd);
        }
    }

    shed_worker_remove(fd);
    char queued[MAX_RECOVERED_QUEUE][JOB_ID_LEN];
    int count = jobs_requeue_by_worker(fd, queued, MAX_RECOVERED_QUEUE);
    for (int i = 0; i < count; i++)
        shed_enqueue(queued[i]);
    close(fd);
}

void serve(int L)
{
    while (!shutting_down) {
        int c = accept(L, NULL, NULL);
        if (c == -1) {
            if (errno == EINTR && shutting_down)
                break;
            if (shutting_down)
                break;
            continue;
        }

        char header_buf[MAX_LINE];
        int n = read_line(c, header_buf, sizeof(header_buf));
        if (n <= 0) {
            close(c);
            continue;
        }

        if (strncmp(header_buf, "HELLO ", 6) == 0) {
            int capacity = 0;
            if (sscanf(header_buf, "HELLO %d", &capacity) == 1 && capacity > 0) {
                shed_worker_add(c, capacity);
                pthread_detach(thread_start(serve_worker, c));
            } else {
                write_all(c, "ERR INVALID_ARGUMENT\n", 21);
                close(c);
            }
            continue;
        }

        // client handlers
        if (strncmp(header_buf, "SUBMIT", 6) == 0)
            handle_submit(c, header_buf);
        else if (strncmp(header_buf, "STATUS", 6) == 0)
            handle_status(c, header_buf);
        else if (strncmp(header_buf, "CANCEL", 6) == 0)
            handle_cancel(c, header_buf);
        else if (strncmp(header_buf, "FETCH", 5) == 0)
            handle_fetch(c, header_buf);
        else {
            write_all(c, "ERR UNKNOWN_COMMAND\n", 20);
        }
        close(c);
    }
}

int handle_submit(int c, const char req_buf[])
{
    char command[MAX_LINE];
    int timeout, priority;
    char request_fmt[] = "SUBMIT \"%1000[^\"]\" %d %d";

    if (sscanf(req_buf, request_fmt, command, &timeout, &priority) < 3) {
        write_all(c, "ERR BAD_REQUEST\n", 16);
        return 0;
    }
    if (!validate_submit(timeout, priority)) {
        write_all(c, "ERR INVALID_ARGUMENT\n", 21);
        return 0;
    }

    char new_job_id[JOB_ID_LEN];
    if (jobs_create(command, timeout, priority, new_job_id) < 0) {
        write_all(c, "ERR INTERNAL\n", 13);
        return 0;
    }
    shed_enqueue(new_job_id);
    char resp[JOB_ID_LEN + 2];
    snprintf(resp, sizeof(resp), "%s\n", new_job_id);
    write_all(c, resp, strlen(resp));
    return 0;
}

int handle_status(int c, const char req_buf[])
{
    char jobID[JOB_ID_LEN];

    if (sscanf(req_buf, "STATUS %7s", jobID) < 1) {
        write_all(c, "ERR BAD_REQUEST\n", 16);
        return 0;
    }
    Job* j = jobs_find(jobID);

    if (j == NULL) {
        char* err = "ERR JOB_NOT_FOUND\n";
        write_all(c, err, strlen(err));
        return 0;
    }

    pthread_mutex_lock(&j->lock);
    JobState state = j->state;
    int exit_code = j->exit_code;
    pthread_mutex_unlock(&j->lock);

    char response[64];
    if (state == DONE) {
        snprintf(response, sizeof(response), "%s DONE %d\n", jobID, exit_code);
    }
    else if (state == TIMEOUT) {
        snprintf(response, sizeof(response), "%s KILLED TIMEOUT\n", jobID);
    }
    else if (state == SIGNAL) {
        snprintf(response, sizeof(response), "%s KILLED SIGNAL %d\n", jobID,
            (exit_code >= 128) ? (exit_code - 128) : exit_code);
    }
    else {
        const char* state_str;

        switch (state) {
        case QUEUED:
            state_str = "QUEUED";
            break;
        case RUNNING:
            state_str = "RUNNING";
            break;
        case CANCELLED:
            state_str = "CANCELLED";
            break;
        default:
            state_str = "UNKNOWN";
            break;
        }
        snprintf(response, sizeof(response), "%s %s\n", jobID, state_str);
    }

    write_all(c, response, strlen(response));
    return 0;
}

int handle_cancel(int c, const char req_buf[])
{
    char jobID[JOB_ID_LEN];

    if (sscanf(req_buf, "CANCEL %7s", jobID) < 1) {
        write_all(c, "ERR BAD_REQUEST\n", 16);
        return 0;
    }

    Job* j = jobs_find(jobID);

    if (j == NULL) {
        char* err = "ERR JOB_NOT_FOUND\n";
        write_all(c, err, strlen(err));
        return 0;
    }

    pthread_mutex_lock(&j->lock);
    JobState state = j->state;
    int worker_fd = j->worker_fd;
    pthread_mutex_unlock(&j->lock);

    char response[64];

    if (state == QUEUED) {
        if (jobs_set_state(jobID, CANCELLED) != 0) {
            snprintf(response, sizeof(response), "%s ALREADY FINISHED\n", jobID);
        } else {
            snprintf(response, sizeof(response), "%s CANCELLED\n", jobID);
        }
        write_all(c, response, strlen(response));
        return 0;
    }
    else if (state == RUNNING) {
        if (worker_fd < 0) {
            write_all(c, "ERR WORKER_UNREACHABLE\n", 23);
            return 0;
        }

        char worker_request[32];
        snprintf(worker_request, sizeof(worker_request), "CANCEL %s\n", jobID);

        if (write_all(worker_fd, worker_request, strlen(worker_request)) != 0) {
            write_all(c, "ERR WORKER_UNREACHABLE\n", 23);
            return 0;
        }

        char worker_response[16];
        if (read_line(worker_fd, worker_response, sizeof(worker_response)) <= 0 ||
            strncmp(worker_response, "FAIL", 4) == 0) {
            snprintf(response, sizeof(response), "%s ALREADY FINISHED\n", jobID);
            write_all(c, response, strlen(response));
            return 0;
        }

        if (jobs_set_state(jobID, CANCELLED) != 0) {
            snprintf(response, sizeof(response), "%s ALREADY FINISHED\n", jobID);
        } else {
            snprintf(response, sizeof(response), "%s CANCELLED\n", jobID);
        }
        write_all(c, response, strlen(response));
        return 0;
    }

    // STATE = DONE, TIMEOUT, SIGNAL, CANCELLED
    snprintf(response, sizeof(response), "%s ALREADY FINISHED\n", jobID);
    write_all(c, response, strlen(response));
    return 0;
}

int handle_fetch(int c, const char req_buf[])
{
    char jobID[JOB_ID_LEN];

    if (sscanf(req_buf, "FETCH %7s", jobID) < 1) {
        write_all(c, "ERR BAD_REQUEST\n", 16);
        return 0;
    }

    char* out_buf = malloc(MAX_OUTPUT);
    if (out_buf == NULL) {
        write_all(c, "ERR INTERNAL\n", 13);
        return 0;
    }

    int output_length = 0;
    JobState state = UNKNOWN;
    if (jobs_get_output(jobID, out_buf, MAX_OUTPUT, &output_length, &state) != 0) {
        free(out_buf);
        write_all(c, "ERR JOB_NOT_FOUND\n", 18);
        return 0;
    }

    if (state != DONE && state != TIMEOUT && state != SIGNAL && state != CANCELLED) {
        free(out_buf);
        write_all(c, "NOT_FINISHED\n", 13);
        return 0;
    }

    char response[64];
    snprintf(response, sizeof(response), "READY %d\n", output_length);
    write_all(c, response, strlen(response));
    if (output_length > 0)
        write_all(c, out_buf, output_length);
    free(out_buf);
    return 0;
}
