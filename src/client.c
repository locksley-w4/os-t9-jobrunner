/* Protocol/client (Asadbek): implement the four CLI verbs, send the agreed
 * framed requests, print the exact required responses, and return contract
 * exit codes. Keep parsing and wire formats aligned with docs/protocol.md.
 */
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
        if (argc != 5)
        {
            printf(STATUS_USAGE_ERROR_MSG, argv[0]);
            return 1;
        }

        handle_status(argc, argv);
    }
    else if (strcmp(action, "cancel") == 0)
    {
        if (argc != 5)
        {
            printf(CANCEL_USAGE_ERROR_MSG, argv[0]);
            return 1;
        }

        handle_cancel(argc, argv);
    }
    else if (strcmp(action, "fetch") == 0)
    {
        if (argc != 5)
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
    if (message_size < 0 || message_size > MAX_LINE)
    {
        printf("Message is too long, aborting..\n");
        exit(1);
    }

    int c = client_connect(host_address, host_port);
    write_all(c, message, message_size);

    char response[32]; // jobID or error message

    size_t n = read_line(c, response, sizeof(response));

    // TODO - add ERR handlers
    if (!n)
    {
        printf("Server disconnected\n");
        exit(1);
    }

    printf("%s\n", response);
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
    write_all(c, message, message_size);

    char response[128];

    size_t n = read_line(c, response, sizeof(response));

    if (!n)
    {
        printf("Server disconnected\n");
        exit(1);
    }

    int is_unknown = strncmp(response, "ERR JOB_NOT_FOUND", 18) == 0;
    
    if(is_unknown) {
        printf("%s UNKNOWN", argv[4]);
        exit(2);
    }

    printf("%s\n", response);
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
    write_all(c, message, message_size);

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
    int job_not_found = strncmp(response_header, "ERR JOB_NOT_FOUND", 5) == 0;

    if (job_not_found)
    {
        fprintf(stderr, "%s UNKNOWN", argv[4]);
        exit(2);
    }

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

    while (read_length < output_length)
    {
        size_t to_read = sizeof(output_buffer);
        if ((output_length - read_length) < to_read)
        {
            to_read = output_length - read_length;
        }
        ssize_t bytes = read(c, output_buffer, to_read);
        if (bytes <= 0)
            break;
        write(STDOUT_FILENO, output_buffer, bytes);

        read_length += bytes;
    }

    if (read_length < output_length)
    {
        printf("Server disconnected, failed to receive full output.\n");
        exit(1);
    }

    exit(0);
}
