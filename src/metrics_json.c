#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include "metrics_json.h"
#include "runtime.h"
#include "coordinator_tasks.h"
#include "runtime_stats.h"

static long read_rss_kb(void)
{
    FILE *fp = fopen("/proc/self/status", "r");

    if (fp == NULL)
    {
        return 0;
    }

    char line[256];
    long rss_kb = 0;

    while (fgets(line, sizeof(line), fp) != NULL)
    {
        if (strncmp(line, "VmRSS:", 6) == 0)
        {
            if (sscanf(line + 6, "%ld", &rss_kb) != 1)
            {
                rss_kb = 0;
            }
            break;
        }
    }

    fclose(fp);
    return rss_kb;
}

static void read_cpu_ms(double *user_ms, double *system_ms)
{
    struct rusage usage;

    *user_ms = 0.0;
    *system_ms = 0.0;

    if (getrusage(RUSAGE_SELF, &usage) == 0)
    {
        *user_ms =
            (double)usage.ru_utime.tv_sec * 1000.0 +
            (double)usage.ru_utime.tv_usec / 1000.0;
        *system_ms =
            (double)usage.ru_stime.tv_sec * 1000.0 +
            (double)usage.ru_stime.tv_usec / 1000.0;
    }
}

static int count_inflight(struct InFlightTable *table)
{
    int inflight = 0;

    if (table == NULL)
    {
        return 0;
    }

    for (size_t i = 0; i < table->capacity; i++)
    {
        if (table->entries[i].in_use)
        {
            inflight++;
        }
    }

    return inflight;
}

static int count_active_workers(struct Runtime *runtime)
{
    int active = 0;

    if (runtime == NULL)
    {
        return 0;
    }

    for (int i = 0; i < runtime->registry.count; i++)
    {
        if (runtime->registry.workers[i].status == WORKER_ACTIVE)
        {
            active++;
        }
    }

    return active;
}

int build_metrics_http_response_ex(struct Runtime *runtime,
                                   struct InFlightTable *table,
                                   int draining,
                                   char *buffer,
                                   size_t max_len)
{
    if (runtime == NULL || table == NULL || buffer == NULL)
    {
        return 0;
    }

    int queue = 0;
    if (runtime->task_manager != NULL)
    {
        queue = runtime->task_manager->queue.count;
    }

    int inflight = count_inflight(table);
    int active_workers = count_active_workers(runtime);

    double avg_qw_ms = get_average_queue_wait(&runtime->stats) * 1000.0;
    double avg_exec_ms = get_average_execution_time(&runtime->stats) * 1000.0;

    long rss_kb = read_rss_kb();

    double cpu_user_ms = 0.0;
    double cpu_system_ms = 0.0;
    read_cpu_ms(&cpu_user_ms, &cpu_system_ms);

    double fsync_avg_ms = 0.0;

    if (runtime->wal.fsync_calls > 0)
    {
        fsync_avg_ms = runtime->wal.fsync_seconds * 1000.0 /
                       (double)runtime->wal.fsync_calls;
    }

    /*
     * We include Access-Control-Allow-Origin so a local HTML file
     * can fetch this data without CORS blocking it.
     */
    int n = snprintf(buffer, max_len,
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n"
        "{\n"
        "  \"queue\": %d,\n"
        "  \"inflight\": %d,\n"
        "  \"workers\": %d,\n"
        "  \"active_workers\": %d,\n"
        "  \"submitted\": %d,\n"
        "  \"completed\": %d,\n"
        "  \"failed\": %d,\n"
        "  \"timed_out\": %d,\n"
        "  \"unknown\": %d,\n"
        "  \"draining\": %d,\n"
        "  \"avg_queue_wait_ms\": %.2f,\n"
        "  \"avg_exec_ms\": %.2f,\n"
        "  \"rss_kb\": %ld,\n"
        "  \"cpu_user_ms\": %.3f,\n"
        "  \"cpu_system_ms\": %.3f,\n"
        "  \"wal_fsync_calls\": %llu,\n"
        "  \"wal_fsync_avg_ms\": %.3f\n"
        "}\n",
        queue, inflight,
        runtime->registry.count, active_workers,
        runtime->stats.tasks_submitted,
        runtime->stats.tasks_completed,
        runtime->stats.tasks_failed,
        runtime->stats.tasks_timed_out,
        runtime->stats.tasks_unknown,
        draining ? 1 : 0,
        avg_qw_ms, avg_exec_ms,
        rss_kb,
        cpu_user_ms, cpu_system_ms,
        (unsigned long long)runtime->wal.fsync_calls,
        fsync_avg_ms);

    if (n <= 0 || (size_t)n >= max_len)
    {
        return 0;
    }

    return 1;
}

int build_metrics_http_response(struct Runtime *runtime,
                                struct InFlightTable *table,
                                char *buffer,
                                size_t max_len)
{
    return build_metrics_http_response_ex(runtime, table, 0,
                                          buffer, max_len);
}

int build_prometheus_http_response(struct Runtime *runtime,
                                   struct InFlightTable *table,
                                   int draining,
                                   char *buffer,
                                   size_t max_len)
{
    if (runtime == NULL || table == NULL || buffer == NULL)
    {
        return 0;
    }

    int queue = 0;
    if (runtime->task_manager != NULL)
    {
        queue = runtime->task_manager->queue.count;
    }

    int inflight = count_inflight(table);
    int active_workers = count_active_workers(runtime);

    double avg_qw = get_average_queue_wait(&runtime->stats);
    double avg_exec = get_average_execution_time(&runtime->stats);

    long rss_kb = read_rss_kb();

    double cpu_user_ms = 0.0;
    double cpu_system_ms = 0.0;
    read_cpu_ms(&cpu_user_ms, &cpu_system_ms);

    double cpu_total_seconds = (cpu_user_ms + cpu_system_ms) / 1000.0;

    int n = snprintf(buffer, max_len,
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/plain; version=0.0.4; charset=utf-8\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n"
        "# HELP idr_queue_depth Tasks waiting for a worker.\n"
        "# TYPE idr_queue_depth gauge\n"
        "idr_queue_depth %d\n"
        "# HELP idr_inflight_tasks Tasks dispatched and awaiting a result.\n"
        "# TYPE idr_inflight_tasks gauge\n"
        "idr_inflight_tasks %d\n"
        "# HELP idr_workers_registered Registered workers.\n"
        "# TYPE idr_workers_registered gauge\n"
        "idr_workers_registered %d\n"
        "# HELP idr_workers_active Live workers.\n"
        "# TYPE idr_workers_active gauge\n"
        "idr_workers_active %d\n"
        "# HELP idr_tasks_submitted_total Tasks acknowledged and durable.\n"
        "# TYPE idr_tasks_submitted_total counter\n"
        "idr_tasks_submitted_total %d\n"
        "# HELP idr_tasks_completed_total Tasks that completed successfully.\n"
        "# TYPE idr_tasks_completed_total counter\n"
        "idr_tasks_completed_total %d\n"
        "# HELP idr_tasks_failed_total Tasks that failed.\n"
        "# TYPE idr_tasks_failed_total counter\n"
        "idr_tasks_failed_total %d\n"
        "# HELP idr_tasks_timed_out_total Tasks that hit their timeout.\n"
        "# TYPE idr_tasks_timed_out_total counter\n"
        "idr_tasks_timed_out_total %d\n"
        "# HELP idr_tasks_unknown_total Tasks with an unknown outcome.\n"
        "# TYPE idr_tasks_unknown_total counter\n"
        "idr_tasks_unknown_total %d\n"
        "# HELP idr_draining 1 while the coordinator is draining.\n"
        "# TYPE idr_draining gauge\n"
        "idr_draining %d\n"
        "# HELP idr_queue_wait_seconds Average queue wait.\n"
        "# TYPE idr_queue_wait_seconds gauge\n"
        "idr_queue_wait_seconds %.6f\n"
        "# HELP idr_execution_seconds Average execution time.\n"
        "# TYPE idr_execution_seconds gauge\n"
        "idr_execution_seconds %.6f\n"
        "# HELP idr_process_resident_memory_bytes Resident set size.\n"
        "# TYPE idr_process_resident_memory_bytes gauge\n"
        "idr_process_resident_memory_bytes %ld\n"
        "# HELP idr_process_cpu_seconds_total Total CPU time used.\n"
        "# TYPE idr_process_cpu_seconds_total counter\n"
        "idr_process_cpu_seconds_total %.6f\n"
        "# HELP idr_wal_fsync_calls_total WAL fsync calls.\n"
        "# TYPE idr_wal_fsync_calls_total counter\n"
        "idr_wal_fsync_calls_total %llu\n"
        "# HELP idr_wal_fsync_seconds_total Time spent in WAL fsync.\n"
        "# TYPE idr_wal_fsync_seconds_total counter\n"
        "idr_wal_fsync_seconds_total %.6f\n",
        queue, inflight,
        runtime->registry.count, active_workers,
        runtime->stats.tasks_submitted,
        runtime->stats.tasks_completed,
        runtime->stats.tasks_failed,
        runtime->stats.tasks_timed_out,
        runtime->stats.tasks_unknown,
        draining ? 1 : 0,
        avg_qw, avg_exec,
        rss_kb * 1024L,
        cpu_total_seconds,
        (unsigned long long)runtime->wal.fsync_calls,
        runtime->wal.fsync_seconds);

    if (n <= 0 || (size_t)n >= max_len)
    {
        return 0;
    }

    return 1;
}

int build_health_http_response(char *buffer, size_t max_len)
{
    if (buffer == NULL)
    {
        return 0;
    }

    int n = snprintf(buffer, max_len,
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n"
        "{\"status\":\"ok\"}\n");

    return n > 0 && (size_t)n < max_len;
}

int build_ready_http_response(int ready,
                              int draining,
                              char *buffer,
                              size_t max_len)
{
    if (buffer == NULL)
    {
        return 0;
    }

    const char *status = "ok";
    const char *code = "200 OK";

    if (!ready)
    {
        status = "not_ready";
        code = "503 Service Unavailable";
    }
    else if (draining)
    {
        status = "draining";
        code = "503 Service Unavailable";
    }

    int n = snprintf(buffer, max_len,
        "HTTP/1.1 %s\r\n"
        "Content-Type: application/json\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n"
        "{\"status\":\"%s\"}\n",
        code, status);

    return n > 0 && (size_t)n < max_len;
}

int build_not_found_http_response(char *buffer, size_t max_len)
{
    if (buffer == NULL)
    {
        return 0;
    }

    int n = snprintf(buffer, max_len,
        "HTTP/1.1 404 Not Found\r\n"
        "Content-Type: application/json\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n"
        "{\"error\":\"not_found\"}\n");

    return n > 0 && (size_t)n < max_len;
}

int build_bad_request_http_response(char *buffer, size_t max_len)
{
    if (buffer == NULL)
    {
        return 0;
    }

    int n = snprintf(buffer, max_len,
        "HTTP/1.1 400 Bad Request\r\n"
        "Content-Type: application/json\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n"
        "{\"error\":\"bad_request\"}\n");

    return n > 0 && (size_t)n < max_len;
}
