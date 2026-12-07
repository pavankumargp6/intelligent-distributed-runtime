/*
 * Phase 3 Benchmark Harness - Nanosecond-precision benchmarking.
 *
 * Measures end-to-end latency and throughput with persistent connections.
 * Reports p50, p95, p99 percentiles and connection counts.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <dirent.h>

#include "network_protocol.h"
#include "wire_fields.h"
#include "auth.h"
#include "auth_config.h"
#include "runtime_endpoint.h"
#include "client_connection.h"

#define MAX_SAMPLES 100000
#define WARMUP_SAMPLES 1000

static volatile int g_shutdown = 0;

void handle_sigint(int sig)
{
    (void)sig;
    g_shutdown = 1;
}

struct BenchmarkStats
{
    long long *latencies_ns;
    size_t count;
    size_t capacity;
    long long min_ns;
    long long max_ns;
    long long sum_ns;
    int success_count;
    int fail_count;
    int conn_count_start;
    int conn_count_end;
    int connections_opened;
};

int read_tcp_connections()
{
    FILE *fp = fopen("/proc/net/tcp", "r");
    if (!fp)
        return -1;

    char line[256];
    int count = 0;

    /* Skip header */
    fgets(line, sizeof(line), fp);

    while (fgets(line, sizeof(line), fp))
    {
        char local_addr[64], rem_addr[64];
        int st;
        sscanf(line, "%*d: %63s %63s %x", local_addr, rem_addr, &st);
        /* Count established connections to localhost */
        if (st == 0x01) /* TCP_ESTABLISHED */
        {
            count++;
        }
    }

    fclose(fp);
    return count;
}

void stats_init(struct BenchmarkStats *stats, size_t capacity)
{
    stats->latencies_ns = malloc(capacity * sizeof(long long));
    stats->capacity = capacity;
    stats->count = 0;
    stats->min_ns = 9999999999LL;
    stats->max_ns = 0;
    stats->sum_ns = 0;
    stats->success_count = 0;
    stats->fail_count = 0;
    stats->conn_count_start = read_tcp_connections();
    stats->conn_count_end = 0;
    stats->connections_opened = 0;
}

void stats_add(struct BenchmarkStats *stats, long long latency_ns, int success)
{
    if (success)
    {
        if (stats->count < stats->capacity)
        {
            stats->latencies_ns[stats->count++] = latency_ns;
        }
        stats->success_count++;
    }
    else
    {
        stats->fail_count++;
    }

    if (latency_ns < stats->min_ns) stats->min_ns = latency_ns;
    if (latency_ns > stats->max_ns) stats->max_ns = latency_ns;
    stats->sum_ns += latency_ns;
}

int compare_ll(const void *a, const void *b)
{
    long long aa = *(const long long *)a;
    long long bb = *(const long long *)b;
    return (aa > bb) - (aa < bb);
}

void stats_print(struct BenchmarkStats *stats, const char *test_name, double elapsed_sec)
{
    stats->conn_count_end = read_tcp_connections();

    printf("\n========== BENCHMARK RESULTS: %s ==========\n", test_name);
    printf("Duration:           %.3f seconds\n", elapsed_sec);
    printf("Total requests:     %d\n", stats->success_count + stats->fail_count);
    printf("Successful:         %d\n", stats->success_count);
    printf("Failed:             %d\n", stats->fail_count);
    printf("Success rate:       %.2f%%\n",
           (double)stats->success_count * 100.0 / (stats->success_count + stats->fail_count));
    printf("Throughput:         %.0f req/s\n", (double)stats->success_count / elapsed_sec);
    printf("Connections opened: %d (including %d warmup requests)\n",
           stats->connections_opened,
           WARMUP_SAMPLES);
    printf("Connections start:  %d\n", stats->conn_count_start);
    printf("Connections end:    %d\n", stats->conn_count_end);
    printf("Connection delta:   %d\n", stats->conn_count_end - stats->conn_count_start);

    if (stats->count > 0)
    {
        qsort(stats->latencies_ns, stats->count, sizeof(long long), compare_ll);

        size_t p50_idx = stats->count * 50 / 100;
        size_t p95_idx = stats->count * 95 / 100;
        size_t p99_idx = stats->count * 99 / 100;
        size_t p999_idx = stats->count * 999 / 1000;

        printf("\nLatency (nanoseconds):\n");
        printf("  Min:              %lld ns (%.3f ms)\n", stats->min_ns, stats->min_ns / 1e6);
        printf("  p50:              %lld ns (%.3f ms)\n", stats->latencies_ns[p50_idx], stats->latencies_ns[p50_idx] / 1e6);
        printf("  p95:              %lld ns (%.3f ms)\n", stats->latencies_ns[p95_idx], stats->latencies_ns[p95_idx] / 1e6);
        printf("  p99:              %lld ns (%.3f ms)\n", stats->latencies_ns[p99_idx], stats->latencies_ns[p99_idx] / 1e6);
        printf("  p99.9:            %lld ns (%.3f ms)\n", stats->latencies_ns[p999_idx], stats->latencies_ns[p999_idx] / 1e6);
        printf("  Max:              %lld ns (%.3f ms)\n", stats->max_ns, stats->max_ns / 1e6);
        printf("  Mean:             %.0f ns (%.3f ms)\n", (double)stats->sum_ns / stats->count, ((double)stats->sum_ns / stats->count) / 1e6);
    }
    printf("=====================================================\n\n");
}

void stats_free(struct BenchmarkStats *stats)
{
    free(stats->latencies_ns);
    stats->latencies_ns = NULL;
}

int submit_task(struct ClientConnection *conn, int task_num __attribute__((unused)), char *response, size_t response_size)
{
    char plain[NETWORK_MAX_MESSAGE_SIZE];

    memcpy(plain, "SUBMIT", 6);
    size_t offset = 6;

    offset = wire_append_delimiter(plain, sizeof(plain), offset);
    if (offset == 0) return 0;

    offset = wire_append_field(plain, sizeof(plain), offset, "echo");
    if (offset == 0) return 0;

    offset = wire_append_delimiter(plain, sizeof(plain), offset);
    if (offset == 0) return 0;

    offset = wire_append_int(plain, sizeof(plain), offset, 1);
    if (offset == 0) return 0;

    offset = wire_append_delimiter(plain, sizeof(plain), offset);
    if (offset == 0) return 0;

    offset = wire_append_field(plain, sizeof(plain), offset, "bench");
    if (offset == 0) return 0;

    return client_submit_request(conn, plain, response, response_size);
}

void run_benchmark(const char *name, int num_requests, int use_persistent)
{
    struct BenchmarkStats stats;
    stats_init(&stats, num_requests + WARMUP_SAMPLES);

    const char *host = runtime_connect_host();
    int port = runtime_connect_port();

    struct ClientConnection conn;
    memset(&conn, 0, sizeof(conn));

    if (use_persistent)
    {
        if (!client_connect(&conn, host, port))
        {
            fprintf(stderr, "Failed to connect\n");
            stats_free(&stats);
            return;
        }

        stats.connections_opened++;
    }

    char response[AUTH_MAX_SIGNED_SIZE];

    struct timespec start_ts, end_ts;
    clock_gettime(CLOCK_MONOTONIC, &start_ts);

    for (int i = 0; i < num_requests + WARMUP_SAMPLES && !g_shutdown; i++)
    {
        struct timespec req_start, req_end;

        clock_gettime(CLOCK_MONOTONIC, &req_start);

        int ok = 0;
        if (use_persistent)
        {
            ok = submit_task(&conn, i, response, sizeof(response));
        }
        else
        {
            /* One connection per request */
            struct ClientConnection tmp;
            memset(&tmp, 0, sizeof(tmp));
            if (client_connect(&tmp, host, port))
            {
                stats.connections_opened++;
                ok = submit_task(&tmp, i, response, sizeof(response));
                client_disconnect(&tmp);
            }
        }

        clock_gettime(CLOCK_MONOTONIC, &req_end);

        long long latency_ns = (req_end.tv_sec - req_start.tv_sec) * 1000000000LL +
                               (req_end.tv_nsec - req_start.tv_nsec);

        /* Only record non-warmup samples */
        if (i >= WARMUP_SAMPLES)
        {
            stats_add(&stats, latency_ns, ok);
        }
    }

    clock_gettime(CLOCK_MONOTONIC, &end_ts);

    double elapsed_sec = (end_ts.tv_sec - start_ts.tv_sec) +
                         (end_ts.tv_nsec - start_ts.tv_nsec) / 1e9;

    if (use_persistent)
    {
        client_disconnect(&conn);
    }

    stats_print(&stats, name, elapsed_sec);
    stats_free(&stats);
}

struct ChildSample
{
    long long latency_ns;
    int ok;
};

static void child_path(char *buffer, size_t size, int index)
{
    snprintf(buffer, size, "/tmp/idr_bench_child_%d.bin", index);
}

/*
 * One benchmark client process. Each child owns one persistent
 * connection and sends its whole share of requests sequentially,
 * so N children put N requests in flight at the coordinator and
 * give the group-commit path something to batch.
 */
static void run_client_child(int index,
                             int requests,
                             int ready_fd,
                             int start_fd)
{
    const char *host = runtime_connect_host();
    int port = runtime_connect_port();

    struct ClientConnection conn;
    memset(&conn, 0, sizeof(conn));

    int connected = client_connect(&conn, host, port);

    char ready = connected ? 1 : 0;
    ssize_t written = write(ready_fd, &ready, 1);
    (void)written;
    close(ready_fd);

    char start = 0;
    ssize_t got = read(start_fd, &start, 1);
    close(start_fd);

    if (!connected || got != 1)
    {
        if (connected) client_disconnect(&conn);
        _exit(1);
    }

    char path[256];
    child_path(path, sizeof(path), index);

    FILE *out = fopen(path, "wb");

    if (!out)
    {
        client_disconnect(&conn);
        _exit(1);
    }

    char response[AUTH_MAX_SIGNED_SIZE];

    for (int i = 0; i < requests + WARMUP_SAMPLES; i++)
    {
        struct timespec req_start, req_end;

        clock_gettime(CLOCK_MONOTONIC, &req_start);
        int ok = submit_task(&conn, i, response, sizeof(response));
        clock_gettime(CLOCK_MONOTONIC, &req_end);

        if (i < WARMUP_SAMPLES)
        {
            continue;
        }

        struct ChildSample sample;
        sample.latency_ns =
            (req_end.tv_sec - req_start.tv_sec) * 1000000000LL +
            (req_end.tv_nsec - req_start.tv_nsec);
        sample.ok = ok;

        if (fwrite(&sample, sizeof(sample), 1, out) != 1)
        {
            break;
        }
    }

    fclose(out);
    client_disconnect(&conn);
    _exit(0);
}

void run_concurrent_benchmark(const char *name,
                              int num_requests,
                              int clients)
{
    if (clients < 2 || clients > 64)
    {
        fprintf(stderr, "clients must be between 2 and 64\n");
        return;
    }

    int per_client = num_requests / clients;

    if (per_client <= 0)
    {
        fprintf(stderr, "request count too small for %d clients\n", clients);
        return;
    }

    struct BenchmarkStats stats;
    stats_init(&stats, num_requests + clients * WARMUP_SAMPLES);

    int ready_pipe[64][2];
    int start_pipe[64][2];
    pid_t pids[64];

    for (int i = 0; i < clients; i++)
    {
        if (pipe(ready_pipe[i]) != 0 || pipe(start_pipe[i]) != 0)
        {
            perror("pipe");
            stats_free(&stats);
            return;
        }
    }

    for (int i = 0; i < clients; i++)
    {
        pid_t pid = fork();

        if (pid < 0)
        {
            perror("fork");
            stats_free(&stats);
            return;
        }

        if (pid == 0)
        {
            close(ready_pipe[i][0]);
            close(start_pipe[i][1]);

            run_client_child(i, per_client,
                             ready_pipe[i][1],
                             start_pipe[i][0]);
            _exit(1);
        }

        pids[i] = pid;
        close(ready_pipe[i][1]);
        close(start_pipe[i][0]);
    }

    /* Wait until every child has connected. */
    int ready_count = 0;

    for (int i = 0; i < clients; i++)
    {
        char byte = 0;

        if (read(ready_pipe[i][0], &byte, 1) == 1 && byte == 1)
        {
            ready_count++;
        }
        close(ready_pipe[i][0]);
    }

    if (ready_count != clients)
    {
        fprintf(stderr, "%d/%d clients failed to connect\n",
                clients - ready_count, clients);
    }

    stats.connections_opened = ready_count;

    struct timespec start_ts, end_ts;
    clock_gettime(CLOCK_MONOTONIC, &start_ts);

    for (int i = 0; i < clients; i++)
    {
        char start = 1;
        ssize_t written = write(start_pipe[i][1], &start, 1);
        (void)written;
        close(start_pipe[i][1]);
    }

    for (int i = 0; i < clients; i++)
    {
        waitpid(pids[i], NULL, 0);
    }

    clock_gettime(CLOCK_MONOTONIC, &end_ts);

    double elapsed_sec = (end_ts.tv_sec - start_ts.tv_sec) +
                         (end_ts.tv_nsec - start_ts.tv_nsec) / 1e9;

    for (int i = 0; i < clients; i++)
    {
        char path[256];
        child_path(path, sizeof(path), i);

        FILE *in = fopen(path, "rb");

        if (in)
        {
            struct ChildSample sample;

            while (fread(&sample, sizeof(sample), 1, in) == 1)
            {
                stats_add(&stats, sample.latency_ns, sample.ok);
            }

            fclose(in);
        }

        unlink(path);
    }

    stats_print(&stats, name, elapsed_sec);
    stats_free(&stats);
}

int main(int argc, char *argv[])
{
    signal(SIGINT, handle_sigint);
    signal(SIGTERM, handle_sigint);

    if (!auth_config_init())
    {
        fprintf(stderr, "Auth config failed\n");
        return 1;
    }

    int num_requests = 10000;
    if (argc > 1)
    {
        num_requests = atoi(argv[1]);
    }

    int clients = 1;
    if (argc > 2)
    {
        clients = atoi(argv[2]);
    }

    printf("Phase 3 Benchmark Harness\n");
    printf("Requests per test: %d (+%d warmup)\n", num_requests, WARMUP_SAMPLES);
    printf("Host: %s:%d\n", runtime_connect_host(), runtime_connect_port());
    printf("Clients: %d\n", clients);

    if (clients > 1)
    {
        /* Test 1: N persistent connections, group commit path */
        run_concurrent_benchmark("Concurrent Persistent Connections",
                                 num_requests, clients);

        if (g_shutdown) return 0;

        sleep(1); /* Cool down */

        /* Test 2: One connection per request (baseline) */
        run_benchmark("Per-Request Connection", num_requests, 0);
    }
    else
    {
        /* Test 1: Persistent connection */
        run_benchmark("Persistent Connection", num_requests, 1);

        if (g_shutdown) return 0;

        sleep(1); /* Cool down */

        /* Test 2: One connection per request (baseline) */
        run_benchmark("Per-Request Connection", num_requests, 0);
    }

    return 0;
}