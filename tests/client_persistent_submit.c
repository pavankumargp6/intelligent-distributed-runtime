/*
 * Persistent IDR client - maintains connection across multiple submissions.
 *
 * Usage:
 *   ./build/client_persistent_submit [--idempotent] [--timeout SECONDS] \
 *       [--priority VALUE] [--persistent] <command> [args...]
 *
 * Examples:
 *   ./build/client_persistent_submit echo hello
 *   ./build/client_persistent_submit --persistent echo hello
 *   ./build/client_persistent_submit --persistent --idempotent echo hello
 *
 * With --persistent, the connection is kept open for reuse.
 * This is useful for benchmarking and batch submissions.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <limits.h>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "network_protocol.h"
#include "wire_fields.h"
#include "auth.h"
#include "auth_config.h"
#include "runtime_endpoint.h"
#include "client_connection.h"

int main(int argc, char *argv[])
{
    int idempotent = 0;
    int timeout_seconds = 0;
    int timeout_specified = 0;
    int priority = 0;
    int priority_specified = 0;
    int persistent = 0;
    int first_arg = 1;

    const char *runtime_address = runtime_connect_host();
    int runtime_port = runtime_connect_port();

    if (runtime_port < 0)
    {
        fprintf(stderr,
                "IDR_COORDINATOR_PORT must be an integer "
                "between 1 and 65535.\n");
        return 2;
    }

    /*
     * Parse optional flags before the command.
     */
    while (first_arg < argc)
    {
        if (strcmp(argv[first_arg], "--idempotent") == 0)
        {
            idempotent = 1;
            first_arg++;
        }
        else if (strcmp(argv[first_arg], "--timeout") == 0)
        {
            if (first_arg + 1 >= argc)
            {
                fprintf(stderr, "--timeout requires seconds\n");
                return 2;
            }

            char *end = NULL;
            long value = strtol(argv[first_arg + 1], &end, 10);

            if (end == argv[first_arg + 1] ||
                *end != '\0' ||
                value < 0 ||
                value > INT_MAX)
            {
                fprintf(stderr, "Invalid timeout: %s\n",
                        argv[first_arg + 1]);
                return 2;
            }

            timeout_seconds = (int)value;
            timeout_specified = 1;
            first_arg += 2;
        }
        else if (strcmp(argv[first_arg], "--priority") == 0)
        {
            if (first_arg + 1 >= argc)
            {
                fprintf(stderr, "--priority requires value\n");
                return 2;
            }

            char *end = NULL;
            long value = strtol(argv[first_arg + 1], &end, 10);

            if (end == argv[first_arg + 1] || *end != '\0')
            {
                fprintf(stderr, "Invalid priority: %s\n",
                        argv[first_arg + 1]);
                return 2;
            }

            priority = (int)value;
            priority_specified = 1;
            first_arg += 2;
        }
        else if (strcmp(argv[first_arg], "--persistent") == 0)
        {
            persistent = 1;
            first_arg++;
        }
        else
        {
            break;
        }
    }

    if (argc <= first_arg)
    {
        fprintf(stderr,
                "Usage: %s [--idempotent] [--timeout SECONDS] "
                "[--priority VALUE] [--persistent] <command> [args...]\n",
                argv[0]);
        return 2;
    }

    if (!auth_config_init())
    {
        fprintf(stderr,
                "Authentication config invalid. Set "
                "IDR_WORKER_SECRET and IDR_CLIENT_SECRET "
                "(>= %d bytes each), or IDR_INSECURE=1.\n",
                AUTH_CONFIG_MIN_SECRET_BYTES);
        return 1;
    }

    char plain[NETWORK_MAX_MESSAGE_SIZE];

    memcpy(plain, "SUBMIT", 6);
    size_t offset = 6;

    offset = wire_append_delimiter(plain, sizeof(plain), offset);
    if (offset == 0)
    {
        fprintf(stderr, "build failed at 1\n");
        return 1;
    }

    offset = wire_append_field(
        plain, sizeof(plain), offset, argv[first_arg]);

    if (offset == 0)
    {
        fprintf(stderr, "build failed at 2\n");
        return 1;
    }

    offset = wire_append_delimiter(plain, sizeof(plain), offset);
    if (offset == 0)
    {
        fprintf(stderr, "build failed at 3\n");
        return 1;
    }

    offset = wire_append_int(
        plain, sizeof(plain), offset, argc - first_arg - 1);

    if (offset == 0)
    {
        fprintf(stderr, "build failed at 4\n");
        return 1;
    }

    /*
     * Append command arguments.
     */
    for (int i = first_arg + 1; i < argc; i++)
    {
        offset = wire_append_delimiter(
            plain, sizeof(plain), offset);

        if (offset == 0)
        {
            fprintf(stderr, "build failed at 5\n");
            return 1;
        }

        offset = wire_append_field(
            plain, sizeof(plain), offset, argv[i]);

        if (offset == 0)
        {
            fprintf(stderr, "build failed at 6\n");
            return 1;
        }
    }

    /*
     * Append optional trailing fields in protocol order:
     * idempotent, then timeout_seconds, then priority.
     *
     * Include fields when either option was specified, maintaining
     * positional order.
     */
    if (idempotent || timeout_specified || priority_specified)
    {
        offset = wire_append_delimiter(
            plain, sizeof(plain), offset);

        if (offset == 0)
        {
            fprintf(stderr, "build failed at 7\n");
            return 1;
        }

        offset = wire_append_int(
            plain, sizeof(plain), offset, idempotent);

        if (offset == 0)
        {
            fprintf(stderr, "build failed at 8\n");
            return 1;
        }

        offset = wire_append_delimiter(
            plain, sizeof(plain), offset);

        if (offset == 0)
        {
            fprintf(stderr, "build failed at 9\n");
            return 1;
        }

        offset = wire_append_int(
            plain, sizeof(plain), offset, timeout_seconds);

        if (offset == 0)
        {
            fprintf(stderr, "build failed at 10\n");
            return 1;
        }

        offset = wire_append_delimiter(
            plain, sizeof(plain), offset);

        if (offset == 0)
        {
            fprintf(stderr, "build failed at 11\n");
            return 1;
        }

        offset = wire_append_int(
            plain, sizeof(plain), offset, priority);

        if (offset == 0)
        {
            fprintf(stderr, "build failed at 12\n");
            return 1;
        }
    }

    /*
     * Use persistent connection.
     */
    struct ClientConnection conn;
    memset(&conn, 0, sizeof(conn));

    if (!client_connect(&conn, runtime_address, runtime_port))
    {
        fprintf(stderr, "Failed to connect to coordinator\n");
        return 1;
    }

    char final_response[AUTH_MAX_SIGNED_SIZE];

    if (!client_submit_request(&conn, plain, final_response, sizeof(final_response)))
    {
        fprintf(stderr, "Submit request failed\n");
        if (!persistent)
        {
            client_disconnect(&conn);
        }
        return 1;
    }

    printf("Submitting: %s\n", plain);
    fflush(stdout);

    printf("Response: %s\n", final_response);

    if (strncmp(final_response, "SUBMIT_ACK|", 11) == 0)
    {
        /* Parse task_id and optional backpressure flag */
        const char *ptr = final_response + 11;
        int task_id = 0;
        int backpressure = 0;

        /* Parse task_id */
        while (*ptr && *ptr != '|')
        {
            if (*ptr >= '0' && *ptr <= '9')
            {
                task_id = task_id * 10 + (*ptr - '0');
            }
            ptr++;
        }

        /* Parse optional backpressure flag */
        if (*ptr == '|')
        {
            ptr++;
            if (*ptr == '1')
            {
                backpressure = 1;
            }
        }

        printf("PASS: task accepted, id=%d", task_id);
        if (backpressure)
        {
            printf(" (BACKPRESSURE)");
        }
        printf("\n");

        if (!persistent)
        {
            client_disconnect(&conn);
        }
        return 0;
    }

    if (!persistent)
    {
        client_disconnect(&conn);
    }

    printf("FAIL: submission rejected\n");
    return 1;
}