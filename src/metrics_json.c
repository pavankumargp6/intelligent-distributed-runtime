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

int build_metrics_http_response(struct Runtime *runtime,
                                struct InFlightTable *table,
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

    int inflight = 0;
    for (size_t i = 0; i < table->capacity; i++)
    {
        if (table->entries[i].in_use)
        {
            inflight++;
        }
    }

    double avg_qw_ms = get_average_queue_wait(&runtime->stats) * 1000.0;
    double avg_exec_ms = get_average_execution_time(&runtime->stats) * 1000.0;

    long rss_kb = read_rss_kb();

    struct rusage usage;
    double cpu_user_ms = 0.0;
    double cpu_system_ms = 0.0;

    if (getrusage(RUSAGE_SELF, &usage) == 0)
    {
        cpu_user_ms =
            (double)usage.ru_utime.tv_sec * 1000.0 +
            (double)usage.ru_utime.tv_usec / 1000.0;
        cpu_system_ms =
            (double)usage.ru_stime.tv_sec * 1000.0 +
            (double)usage.ru_stime.tv_usec / 1000.0;
    }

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
        "Connection: close\r\n"
        "\r\n"
        "{\n"
        "  \"queue\": %d,\n"
        "  \"inflight\": %d,\n"
        "  \"submitted\": %d,\n"
        "  \"completed\": %d,\n"
        "  \"failed\": %d,\n"
        "  \"timed_out\": %d,\n"
        "  \"unknown\": %d,\n"
        "  \"avg_queue_wait_ms\": %.2f,\n"
        "  \"avg_exec_ms\": %.2f,\n"
        "  \"rss_kb\": %ld,\n"
        "  \"cpu_user_ms\": %.3f,\n"
        "  \"cpu_system_ms\": %.3f,\n"
        "  \"wal_fsync_calls\": %llu,\n"
        "  \"wal_fsync_avg_ms\": %.3f\n"
        "}\n",
        queue, inflight,
        runtime->stats.tasks_submitted,
        runtime->stats.tasks_completed,
        runtime->stats.tasks_failed,
        runtime->stats.tasks_timed_out,
        runtime->stats.tasks_unknown,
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
