#include "shed.h"
#include "jobs.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <stdbool.h>
#include "net.h"

// TODO(Asadbek)

#define USAGE_ERROR_MSG "Invalid usage.\nFollow the format: %s <server-port>\n"

#define POOL 8

void serve(int L);
int handle_submit(int c, const char req_buf[]);
int handle_status(int c, const char req_buf[]);
int handle_cancel(int c, const char req_buf[]);
int handle_fetch(int c, const char req_buf[]);

int main(int argc, char *argv[])
{
    struct sigaction sa;
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGPIPE, &sa, NULL);

    int shutdown = 0;
    if (argc < 2)
    {
        printf(USAGE_ERROR_MSG, argv[0]);
        return 1;
    }

    int L = server_listen(atoi(argv[1]));
    thread_t servers[POOL];

    for (int i = 0; i < POOL; i++)
    {
        // if (fork() == 0)
        // {
        //     while (1)
        //     {
        //         int c = server_accept(L);
        //         serve(c);
        //         close(c);
        //     }
        // }
        servers[i] = thread_start(serve, L);
    }

    while (!shutdown)
    {
        WorkerJobPair p = shed_next();
        Job *j = jobs_find(p.job_id);
        if (j == NULL)
            continue;

        char message[MAX_LINE];
        snprintf(message, MAX_LINE, FMT_WORKER_JOB, p.job_id, j->timeout, j->priority, j->command);
        jobs_set_state(p.job_id, RUNNING);

        if (write_all(p.worker_fd, message, strlen(message)) != 0)
        {
            jobs_set_state(p.job_id, QUEUED);
            continue;
        }
    }

    for (int i = 0; i < POOL; i++)
    {
        thread_join(servers[i]);
    }
    close(L);
    return 0;
}

void serve(int L)
{
    while (1)
    {
        int c = server_accept(L);
        char header_buf[MAX_LINE];
        read_line(c, header_buf, sizeof(header_buf));

        // client handlers
        if (strncmp(header_buf, "SUBMIT", 6) == 0)
            handle_submit(c, header_buf);
        else if (strncmp(header_buf, "STATUS", 6) == 0)
            handle_status(c, header_buf);
        else if (strncmp(header_buf, "CANCEL", 6) == 0)
            handle_cancel(c, header_buf);
        else if (strncmp(header_buf, "FETCH", 5) == 0)
            handle_fetch(c, header_buf);
        else
        {
            printf("Unknown request. Ignoring..\n");
        }
        close(c);
    }
}

int handle_submit(int c, const char req_buf[])
{
    char command[1024];
    int timeout, priority;
    char request_fmt[] = "SUBMIT \"%1000[^\"]\" %d %d";

    if (sscanf(req_buf, request_fmt, command, &timeout, &priority) < 3)
    {
        write(c, "ERR BAD_REQUEST\n", 16);
        return 0;
    }
    char new_job_id[JOB_ID_LEN];

    if (jobs_create(command, timeout, priority, new_job_id) < 0)
    {
        write_all(c, "ERR INTERNAL\n", 13);
        return 0;
    }
    shed_enqueue(new_job_id);
    char resp[JOB_ID_LEN + 2];
    snprintf(resp, sizeof(resp), "%s\n", new_job_id);
    write_all(c, resp, strlen(resp));
    return 1;
};

int handle_status(int c, const char req_buf[])
{
    char jobID[JOB_ID_LEN];

    if (sscanf(req_buf, "STATUS %7s", jobID) < 1)
    {
        write(c, "ERR BAD_REQUEST\n", 16);
        return 0;
    }
    Job *j = jobs_find(jobID);

    if (j == NULL)
    {
        char *err = "ERR JOB_NOT_FOUND\n";
        write_all(c, err, strlen(err));
        return 0;
    }

    char response[64];
    if (j->state == DONE)
    {
        snprintf(response, sizeof(response), "%s DONE %d", jobID, j->exit_code);
    }
    else if (j->state == TIMEOUT)
    {
        snprintf(response, sizeof(response), "%s KILLED TIMEOUT", jobID);
    }
    else if (j->state == SIGNAL)
    {
        snprintf(response, sizeof(response), "%s KILLED SIGNAL %d", jobID, j->exit_code - 128);
    }
    else
    {
        const char *state_str;

        switch (j->state)
        {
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
        snprintf(response, sizeof(response), "%s %s", jobID, state_str);
    }

    write_all(c, response, sizeof(response));
    return 1;
}

int handle_cancel(int c, const char req_buf[])
{
    // todo
}

int handle_fetch(int c, const char req_buf[])
{
    // todo
}