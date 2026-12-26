#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include "workload_routing.h"

#include "worker_registration.h"
#include "worker_registry.h"

int build_worker_registration(
    const struct Worker *worker,
    char *buffer,
    int buffer_size)
{
    if (worker == NULL ||
        buffer == NULL ||
        buffer_size <= 0 || idr_dedicated_worker(worker))
    {
        return 0;
    }

    int written = snprintf(
        buffer,
        buffer_size,
        "REGISTER|%d|%.2f|%ld",
        worker->id,
        worker->resources.total_cpu_percent,
        worker->resources.total_memory_mb
    );

    if (written < 0 ||
        written >= buffer_size)
    {
        return 0;
    }

    return 1;
}

int build_worker_registration_with_load(
    const struct Worker *worker,
    int running_tasks,
    int max_running_tasks,
    char *buffer,
    int buffer_size)
{
    if (worker == NULL ||
        buffer == NULL ||
        buffer_size <= 0)
    {
        return 0;
    }

    int written;
    if (idr_dedicated_worker(worker)) {
        int cuda=worker->cuda_workload_path[0]!=0;
        if ((cuda && worker->cpu_workload_path[0]) ||
            !(cuda ? idr_cuda_path_valid(worker->cuda_workload_path) : idr_cpu_path_valid(worker->cpu_workload_path)) ||
            running_tasks != 0 || max_running_tasks != idr_dedicated_capacity(worker)) return 0;
        if (worker->cuda_stream_slots && (!cuda || !worker->gpu_memory_budget_bytes ||
            worker->cuda_stream_slots<1 || worker->cuda_stream_slots>IDR_STREAM_MAX_SLOTS ||
            worker->gpu_memory_budget_bytes>IDR_STREAM_MAX_BUDGET || worker->gpu_memory_budget_bytes%8)) return 0;
        if (worker->gpu_memory_budget_bytes) {
            if (!cuda) return 0;
            written = snprintf(buffer, buffer_size,
                "REGISTER|%d|%.2f|%ld|0|%d|%s|%s|%llu",worker->id,
                worker->resources.total_cpu_percent,worker->resources.total_memory_mb,
                max_running_tasks,worker->cuda_stream_slots?"CUDA_STREAM_V1":"CUDA_MEM_V1",worker->cuda_workload_path,(unsigned long long)worker->gpu_memory_budget_bytes);
        } else written = snprintf(buffer, buffer_size,
            "REGISTER|%d|%.2f|%ld|0|1|%s|%s", worker->id,
            worker->resources.total_cpu_percent, worker->resources.total_memory_mb,
            cuda?"CUDA_V1":"CPU_V1",cuda?worker->cuda_workload_path:worker->cpu_workload_path);
    } else {
        written = snprintf(buffer, buffer_size, "REGISTER|%d|%.2f|%ld|%d|%d",
            worker->id, worker->resources.total_cpu_percent, worker->resources.total_memory_mb,
            running_tasks, max_running_tasks);
    }

    if (written < 0 ||
        written >= buffer_size)
    {
        return 0;
    }

    return 1;
}

/* Exact token count prevents malformed capability messages from silently
 * downgrading via the legacy parser. Numeric conversions are bounded. */
static int parse_long_field(const char *s, long min, long max, long *value)
{
    char *end;
    errno = 0;
    long n = strtol(s, &end, 10);
    if (errno || end == s || *end || n < min || n > max) return 0;
    *value = n;
    return 1;
}

static int parse_registration(const char *message, struct Worker *worker,
                              int *running_tasks, int *max_running_tasks, int with_load)
{
    if (!message || !worker || strlen(message) >= WORKER_REGISTRATION_MESSAGE_SIZE)
        return 0;
    char buf[WORKER_REGISTRATION_MESSAGE_SIZE];
    strcpy(buf, message);
    char *fields[9] = {buf};
    size_t count = 1;
    for (char *p = buf; *p; ++p) {
        if (*p == '|') {
            if (count == 9) return 0;
            *p = '\0';
            fields[count++] = p + 1;
        }
    }
    if (strcmp(fields[0], "REGISTER") ||
        (with_load ? (count != 6 && count != 8 && count != 9) : count != 4))
        return 0;
    long id, mem, running = 0, max = DEFAULT_WORKER_MAX_TASKS;
    char *end;
    errno = 0;
    double cpu = strtod(fields[2], &end);
    if (errno || end == fields[2] || *end || !isfinite(cpu) || cpu <= 0 ||
        !parse_long_field(fields[1], 1, INT_MAX, &id) ||
        !parse_long_field(fields[3], 1, LONG_MAX, &mem))
        return 0;
    if (with_load &&
        (!parse_long_field(fields[4], INT_MIN, INT_MAX, &running) ||
         !parse_long_field(fields[5], INT_MIN, INT_MAX, &max)))
        return 0;
    struct Worker tmp = {0};
    tmp.id = (int)id;
    tmp.resources.total_cpu_percent = tmp.resources.available_cpu_percent = cpu;
    tmp.resources.total_memory_mb = tmp.resources.available_memory_mb = mem;
    if (count == 9) {
        int stream=!strcmp(fields[6],"CUDA_STREAM_V1");
        if (running!=0 || (stream ? (max<1 || max>IDR_STREAM_MAX_SLOTS) : (max!=1 || strcmp(fields[6],"CUDA_MEM_V1"))) ||
            !idr_cuda_path_valid(fields[7]) || !idr_gpu_u64(fields[8],&tmp.gpu_memory_budget_bytes) ||
            !tmp.gpu_memory_budget_bytes) return 0;
        if (stream) {
            if (tmp.gpu_memory_budget_bytes>IDR_STREAM_MAX_BUDGET || tmp.gpu_memory_budget_bytes%8) return 0;
            tmp.cuda_stream_slots=(int)max;
        }
        strcpy(tmp.cuda_workload_path,fields[7]);
    } else if (count == 8) {
        if (running != 0 || max != 1) return 0;
        if (!strcmp(fields[6],"CUDA_V1") && idr_cuda_path_valid(fields[7]))
            strcpy(tmp.cuda_workload_path,fields[7]);
        else if (!strcmp(fields[6],"CPU_V1") && idr_cpu_path_valid(fields[7]))
            strcpy(tmp.cpu_workload_path,fields[7]);
        else return 0;
    }
    *worker = tmp;
    if (running_tasks) *running_tasks = running >= 0 ? (int)running : 0;
    if (max_running_tasks) *max_running_tasks = max > 0 ? (int)max : DEFAULT_WORKER_MAX_TASKS;
    return 1;
}

int parse_worker_registration(const char *message, struct Worker *worker)
{
    return parse_registration(message, worker, NULL, NULL, 0);
}

int parse_worker_registration_with_load(const char *message, struct Worker *worker,
                                        int *running_tasks, int *max_running_tasks)
{
    if (!running_tasks || !max_running_tasks) return 0;
    return parse_registration(message, worker, running_tasks, max_running_tasks, 1);
}

int build_worker_heartbeat(
    const struct Worker *worker,
    char *buffer,
    int buffer_size)
{
    if (worker == NULL ||
        buffer == NULL ||
        buffer_size <= 0)
    {
        return 0;
    }

    int written = snprintf(
        buffer,
        buffer_size,
        "HEARTBEAT|%d",
        worker->id
    );

    if (written < 0 ||
        written >= buffer_size)
    {
        return 0;
    }

    return 1;
}

int build_worker_heartbeat_with_load(
    const struct Worker *worker,
    int running_tasks,
    int max_running_tasks,
    char *buffer,
    int buffer_size)
{
    if (worker == NULL ||
        buffer == NULL ||
        buffer_size <= 0)
    {
        return 0;
    }

    int written = snprintf(
        buffer,
        buffer_size,
        "HEARTBEAT|%d|%d|%d",
        worker->id,
        running_tasks,
        max_running_tasks
    );

    if (written < 0 ||
        written >= buffer_size)
    {
        return 0;
    }

    return 1;
}

int parse_worker_heartbeat(
    const char *message,
    int *worker_id)
{
    if (message == NULL ||
        worker_id == NULL)
    {
        return 0;
    }

    int parsed_id;

    int fields = sscanf(
        message,
        "HEARTBEAT|%d",
        &parsed_id
    );

    if (fields != 1)
    {
        return 0;
    }

    if (parsed_id <= 0)
    {
        return 0;
    }

    *worker_id = parsed_id;

    return 1;
}

int parse_worker_heartbeat_with_load(
    const char *message,
    int *worker_id,
    int *running_tasks,
    int *max_running_tasks)
{
    if (message == NULL ||
        worker_id == NULL ||
        running_tasks == NULL ||
        max_running_tasks == NULL)
    {
        return 0;
    }

    int parsed_id;
    int parsed_running;
    int parsed_max;

    int fields = sscanf(
        message,
        "HEARTBEAT|%d|%d|%d",
        &parsed_id,
        &parsed_running,
        &parsed_max
    );

    if (fields != 3)
    {
        return 0;
    }

    if (parsed_id <= 0)
    {
        return 0;
    }

    *worker_id = parsed_id;
    *running_tasks = parsed_running >= 0 ? parsed_running : 0;
    *max_running_tasks = parsed_max > 0 ? parsed_max : DEFAULT_WORKER_MAX_TASKS;

    return 1;
}
