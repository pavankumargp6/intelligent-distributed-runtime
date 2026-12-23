#ifndef IDR_WORKLOAD_ROUTING_H
#define IDR_WORKLOAD_ROUTING_H

#include <string.h>
#include <stdint.h>
#include "worker.h"

/* Reserved named workload family, not generic command sandboxing.
 * Path must be the same on submitting client and dedicated CUDA worker.
 * No implicit CPU substitution, no arbitrary GPU command inference. */
static inline int idr_cuda_command(const char *command)
{
    const char *base = strrchr(command, '/');
    return strcmp(base ? base + 1 : command, "idr-workload-cuda") == 0;
}

static inline int idr_cuda_path_valid(const char *path)
{
    if (!path || path[0] != '/' || strlen(path) >= TASK_COMMAND_SIZE ||
        !idr_cuda_command(path))
        return 0;
    for (const char *p = path; *p; ++p)
        if ((unsigned char)*p < 33 || (unsigned char)*p > 126 ||
            *p == '|' || *p == ',')
            return 0;
    return 1;
}

static inline int idr_positive_decimal(const char *s, uint64_t min, uint64_t max)
{
    uint64_t n = 0;
    if (!*s) return 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return 0;
        unsigned d = (unsigned)(*s - '0');
        if (n > (UINT64_MAX - d) / 10) return 0;
        n = n * 10 + d;
        if (n > max) return 0;
    }
    return n >= min;
}

static inline int idr_cuda_task_valid(const struct Task *t)
{
    if (!idr_cuda_command(t->command)) return 1;
    /* CUDA workload contract v1. A dedicated worker owns visible device 0. */
    if (!idr_cuda_path_valid(t->command) || t->argument_count != 7 ||
        strcmp(t->arguments[0], "cuda") || strcmp(t->arguments[6], "0"))
        return 0;
    const char *kind = t->arguments[1];
    if (strcmp(kind, "vadd") && strcmp(kind, "reduce") && strcmp(kind, "matmul"))
        return 0;
    return idr_positive_decimal(t->arguments[2], 1, !strcmp(kind, "matmul") ? 512 : 4194304) &&
           idr_positive_decimal(t->arguments[3], 1, UINT32_MAX) &&
           idr_positive_decimal(t->arguments[4], 0, 100) &&
           idr_positive_decimal(t->arguments[5], 1, 1000);
}

static inline int idr_worker_task_compatible(const struct Worker *w, const struct Task *t)
{
    if (idr_cuda_command(t->command))
        return idr_cuda_task_valid(t) && w->cuda_workload_path[0] &&
               strcmp(w->cuda_workload_path, t->command) == 0;
    /* CUDA workers are dedicated; CPU tasks cannot occupy their one slot. */
    return w->cuda_workload_path[0] == '\0';
}

#endif
