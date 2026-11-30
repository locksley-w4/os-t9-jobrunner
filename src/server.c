#include "common.h"
#include "shed.h"
#include "jobs.h"
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <string.h>
#include <sys/wait.h>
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
    for (int i = 0; i < POOL; i++)
    {
        thread_join(servers[i]);
    }
    close(L);
    // while (wait(NULL) > 0)
    // {
    // } /* the parent only waits */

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
    char request_fmt[] = "SUBMIT \"%1023[^\"]\" %d %d";

    if (sscanf(req_buf, request_fmt, command, &timeout, &priority) < 3)
    {
        write(c, "ERR BAD_REQUEST\n", 16);
        return 0;
    }
    char new_job_id[JOB_ID_LEN];

    jobs_create(command, timeout, priority, new_job_id);
    shed_enqueue(new_job_id);
    // TODO 
    return 1;
};

int handle_status(int c, const char req_buf[]);

int handle_cancel(int c, const char req_buf[]);

int handle_fetch(int c, const char req_buf[]);