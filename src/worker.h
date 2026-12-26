#ifndef WORKER_H
#define WORKER_H

#include <stdint.h>
#include "worker_resources.h"

/*
 * Represents one worker node
 * in the distributed runtime.
 */
struct Worker
{
    int id;

    struct WorkerResources resources;

    /* Empty for legacy CPU workers; otherwise trusted, probed CUDA v1
     * executable path. This is a dedicated single-slot worker. */
    char cuda_workload_path[TASK_COMMAND_SIZE];
    /* Opt-in dedicated native CPU workload capability, also one slot. */
    char cpu_workload_path[TASK_COMMAND_SIZE];
    /* Nonzero only for negotiated CUDA_MEM_V1; registration-time budget. */
    uint64_t gpu_memory_budget_bytes;
    int cuda_stream_slots; /* CUDA_STREAM_V1 only: 1 or 2 */
};

/*
 * Initialize a worker and collect
 * its current resource information.
 *
 * Returns:
 *
 * 1 -> success
 * 0 -> failure
 */
int initialize_worker(struct Worker *worker,
                      int id);

/*
 * Refresh the worker's current
 * resource information.
 *
 * Returns:
 *
 * 1 -> success
 * 0 -> failure
 */
int refresh_worker_resources(struct Worker *worker);

#endif
