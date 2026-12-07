/*
 * Soak-test load generator.
 *
 * Usage: soak_load <requests-per-second> [duration-seconds]
 *
 * Maintains one persistent coordinator connection and submits
 * "echo soak" tasks at the requested rate until the duration
 * elapses or the process is signalled. Reconnects on failure.
 * Exits 0 when it sent at least one request and no request was
 * rejected.
 */

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "auth_config.h"
#include "client_connection.h"
#include "network_protocol.h"
#include "runtime_endpoint.h"
#include "wire_fields.h"

static volatile sig_atomic_t g_stop = 0;

static void handle_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static double monotonic_seconds(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
    {
        return 0.0;
    }

    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void sleep_until(double deadline)
{
    double now = monotonic_seconds();

    if (deadline <= now)
    {
        return;
    }

    struct timespec ts;
    double remaining = deadline - now;

    ts.tv_sec = (time_t)remaining;
    ts.tv_nsec = (long)((remaining - (double)ts.tv_sec) * 1e9);

    while (nanosleep(&ts, &ts) != 0 && errno == EINTR && !g_stop)
    {
        /* Keep sleeping the remainder. */
    }
}

int main(int argc, char *argv[])
{
    double rate = 50.0;
    double duration = 0.0;

    if (argc > 1)
    {
        char *end = NULL;
        rate = strtod(argv[1], &end);

        if (end == argv[1] || *end != '\0' || rate <= 0.0 || rate > 100000.0)
        {
            fprintf(stderr, "Invalid rate: %s\n", argv[1]);
            return 2;
        }
    }

    if (argc > 2)
    {
        char *end = NULL;
        duration = strtod(argv[2], &end);

        if (end == argv[2] || *end != '\0' || duration < 0.0)
        {
            fprintf(stderr, "Invalid duration: %s\n", argv[2]);
            return 2;
        }
    }

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    if (!auth_config_init())
    {
        fprintf(stderr, "Auth config failed\n");
        return 1;
    }

    const char *host = runtime_connect_host();
    int port = runtime_connect_port();

    if (port < 0)
    {
        fprintf(stderr, "Invalid coordinator port\n");
        return 1;
    }

    struct ClientConnection conn;
    memset(&conn, 0, sizeof(conn));

    double start = monotonic_seconds();

    while (!g_stop && !client_connect(&conn, host, port))
    {
        sleep_until(monotonic_seconds() + 0.2);
    }

    if (g_stop)
    {
        return 0;
    }

    char response[AUTH_MAX_SIGNED_SIZE];
    long submitted = 0;
    long failed = 0;
    double next_report = monotonic_seconds() + 5.0;
    double next_request = monotonic_seconds();

    while (!g_stop)
    {
        double now = monotonic_seconds();

        if (duration > 0.0 && now - start >= duration)
        {
            break;
        }

        char plain[NETWORK_MAX_MESSAGE_SIZE];
        memcpy(plain, "SUBMIT", 6);
        size_t offset = 6;

        offset = wire_append_delimiter(plain, sizeof(plain), offset);
        if (offset == 0) break;

        offset = wire_append_field(plain, sizeof(plain), offset, "echo");
        if (offset == 0) break;

        offset = wire_append_delimiter(plain, sizeof(plain), offset);
        if (offset == 0) break;

        offset = wire_append_int(plain, sizeof(plain), offset, 1);
        if (offset == 0) break;

        offset = wire_append_delimiter(plain, sizeof(plain), offset);
        if (offset == 0) break;

        offset = wire_append_field(plain, sizeof(plain), offset, "soak");
        if (offset == 0) break;

        if (client_submit_request(&conn, plain, response, sizeof(response)))
        {
            submitted++;
        }
        else
        {
            failed++;

            /* Back off briefly so a down coordinator is not hammered. */
            sleep_until(monotonic_seconds() + 0.2);
            next_request = monotonic_seconds();
        }

        now = monotonic_seconds();

        if (now >= next_report)
        {
            printf("SOAK_LOAD pid=%d submitted=%ld failed=%ld\n",
                   (int)getpid(), submitted, failed);
            fflush(stdout);
            next_report = now + 5.0;
        }

        next_request += 1.0 / rate;

        if (next_request < now - 1.0)
        {
            /* Fell more than a second behind; resynchronize. */
            next_request = now;
        }

        sleep_until(next_request);
    }

    printf("SOAK_LOAD_DONE pid=%d submitted=%ld failed=%ld\n",
           (int)getpid(), submitted, failed);
    fflush(stdout);

    client_disconnect(&conn);

    if (submitted == 0)
    {
        return 1;
    }

    return 0;
}
