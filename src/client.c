#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <string.h>
#include "common.h"
#include <stdbool.h>
#include "net.h"

#define USAGE_ERROR_MSG "Invalid usage.\nFollow the format: %s <server-host> <server-port> <verb> ..\n"
#define SUBMIT_USAGE_ERROR_MSG "Usage: %s <host> <port> submit \"<command>\" <timeout> [priority]\n"
#define STATUS_USAGE_ERROR_MSG "Usage: %s <host> <port> status <job_id>\n"
#define CANCEL_USAGE_ERROR_MSG "Usage: %s <host> <port> cancel <job_id>\n"
#define FETCH_USAGE_ERROR_MSG "Usage: %s <host> <port> fetch <job_id>\n"

void handle_submit(int argc, char *argv[]);
void handle_status(int argc, char *argv[]);
void handle_cancel(int argc, char *argv[]);
void handle_fetch(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    if (argc < 4)
    {
        printf(USAGE_ERROR_MSG, argv[0]);
        return 1;
    }

    char *action = argv[3];

    if (strcmp(action, "submit") == 0)
    {
        if (argc != 6 && argc != 7)
        {
            printf(SUBMIT_USAGE_ERROR_MSG, argv[0]);
            return 1;
        }

        handle_submit(argc, argv);
    }
    else if (strcmp(action, "status") == 0)
    {
        if (argc != 2)
        {
            printf(STATUS_USAGE_ERROR_MSG, argv[0]);
            return 1;
        }

        handle_status(argc, argv);
    }
    else if (strcmp(action, "cancel") == 0)
    {
        if (argc != 2)
        {
            printf(CANCEL_USAGE_ERROR_MSG, argv[0]);
            return 1;
        }

        handle_cancel(argc, argv);
    }
    else if (strcmp(action, "fetch") == 0)
    {
        if (argc != 2)
        {
            printf(FETCH_USAGE_ERROR_MSG, argv[0]);
            return 1;
        }

        handle_fetch(argc, argv);
    }
    else
    {
        printf("Unknown command: %s\n", action);
        printf(USAGE_ERROR_MSG, argv[0]);
        return 1;
    }
    return 0;
}

void handle_submit(int argc, char *argv[])
{
    char *host_address = argv[1];
    int host_port = atoi(argv[2]);
    char message[MAX_LINE];
    int timeout = atoi(argv[5]);
    int priority = 0;
    if (argc > 6)
    {
        priority = atoi(argv[6]);
    }

    if (!validate_submit(timeout, priority))
    {
        printf("Timeout must be >= 1, priority 0-9\n");
        exit(1);
    }

    // for writing formatted string to buffer
    int message_size = snprintf(message, MAX_LINE, FMT_SUBMIT, argv[4], timeout, priority);

    int c = client_connect(host_address, host_port);
    write(c, message, message_size);

    char response[32]; // jobID

    size_t n = read_line(c, response, sizeof(response));

    if (!n)
    {
        printf("Server disconnected\n");
        exit(1);
    }

    printf("%s", response);
    exit(0);
}

void handle_status(int argc, char *argv[])
{
    char *host_address = argv[1];
    int host_port = atoi(argv[2]);
    char message[MAX_LINE];

    // for writing formatted string to buffer
    int message_size = snprintf(message, MAX_LINE, FMT_STATUS, argv[4]);

    int c = client_connect(host_address, host_port);
    write(c, message, message_size);

    char response[128];

    size_t n = read_line(c, response, sizeof(response));

    if (!n)
    {
        printf("Server disconnected\n");
        exit(1);
    }

    printf("%s", response);
    exit(0);
}

void handle_cancel(int argc, char *argv[])
{
    char *host_address = argv[1];
    int host_port = atoi(argv[2]);
    char message[MAX_LINE];

    // for writing formatted string to buffer
    int message_size = snprintf(message, MAX_LINE, FMT_CANCEL, argv[4]);

    int c = client_connect(host_address, host_port);
    write(c, message, message_size);

    char response[128];

    size_t n = read_line(c, response, sizeof(response));

    if (!n)
    {
        printf("Server disconnected\n");
        exit(1);
    }

    char success_prefix[32];
    snprintf(success_prefix, sizeof(success_prefix), "%s CANCELLED", argv[4]);

    int cancel_success = strncmp(response, success_prefix, strlen(success_prefix));
    printf("%s", response);
    exit(cancel_success);
}

void handle_fetch(int argc, char *argv[])
{
    char *host_address = argv[1];
    int host_port = atoi(argv[2]);
    char message[MAX_LINE];

    // for writing formatted string to buffer
    int message_size = snprintf(message, MAX_LINE, FMT_FETCH, argv[4]);

    int c = client_connect(host_address, host_port);
    write_all(c, message, message_size);

    char response_header[128];

    size_t n = read_line(c, response_header, sizeof(response_header));

    if (!n)
    {
        printf("Server disconnected\n");
        exit(1);
    }

    int is_ready = strncmp(response_header, "READY", 5) == 0;

    if (!is_ready)
    {
        fprintf(stderr, "%s NOT FINISHED", argv[4]);
        exit(1);
    }

    int output_length;

    if (sscanf(response_header, "READY %d", &output_length) != 1)
    {
        printf("Unexpected response: %s\n", response_header);
        exit(1);
    }

    if (output_length < 0 || output_length > MAX_OUTPUT)
    {
        printf("Invalid output length prefix: %d\n", output_length);
        exit(1);
    }

    char output_buffer[4096]; // read by 4 KiB chunks, not 4 KiB in total
    int read_length = 0;

    while ((n = read(c, output_buffer, sizeof(output_buffer))) > 0)
    {
        read_length += n;
        printf("%s", output_buffer);
        if(read_length >= output_length) break;
    }

    if (read_length < output_length)
    {
        printf("Server disconnected, failed to receive full output.\n");
        exit(1);
    }

    exit(0);
}