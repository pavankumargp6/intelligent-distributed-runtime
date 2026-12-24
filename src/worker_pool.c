#include <stddef.h>
#include <stdlib.h>

#include "worker_pool.h"
#include "workload_routing.h"
#include "runtime_limits.h"

/*
 * Initialize an empty worker pool with the given capacity.
 *
 * Capacity must be > 0. On allocation failure the pool
 * is left in a zeroed state and the function returns 0.
 */
int initialize_worker_pool(
    struct WorkerPool *pool,
    size_t capacity)
{
    if (pool == NULL || capacity == 0) {
        return 0;
    }

    pool->workers = calloc(capacity, sizeof(struct Worker));
    if (pool->workers == NULL) {
        pool->capacity = 0;
        pool->count = 0;
        return 0;
    }

    pool->capacity = capacity;
    pool->count = 0;

    return 1;
}

/*
 * Destroy the worker pool and free allocated memory.
 */
void destroy_worker_pool(struct WorkerPool *pool)
{
    if (pool == NULL) {
        return;
    }

    free(pool->workers);
    pool->workers = NULL;
    pool->capacity = 0;
    pool->count = 0;
}

/*
 * Add a worker or update an existing worker
 * with the same ID.
 */
int add_worker(struct WorkerPool *pool,
               struct Worker *worker)
{
    if (pool == NULL || worker == NULL ||
        worker->id <= 0) {
        return 0;
    }

    /*
     * Update an existing worker instead of
     * creating a duplicate entry.
     */
    for (int i = 0; i < pool->count; i++) {
        if (pool->workers[i].id == worker->id) {
            pool->workers[i] = *worker;
            return 1;
        }
    }

    /*
     * Enforce capacity for new workers.
     */
    if ((size_t)pool->count >= pool->capacity) {
        return 0;
    }

    /*
     * Add the new worker.
     */
    pool->workers[pool->count] = *worker;
    pool->count++;

    return 1;
}

/*
 * Return the number of workers
 * currently stored in the pool.
 */
int get_worker_count(struct WorkerPool *pool)
{
    if (pool == NULL) {
        return 0;
    }

    return pool->count;
}

/*
 * Find the best worker for a task.
 *
 * A worker is eligible when it has enough
 * CPU and memory for the task.
 *
 * Among eligible workers, select the one
 * with the most available CPU.
 */
int find_best_worker(struct WorkerPool *pool,
                     struct WorkerRegistry *registry,
                     struct Task *task,
                     struct Worker **selected_worker)
{
    if (pool == NULL || registry == NULL ||
        task == NULL || selected_worker == NULL) {
        return 0;
    }

    *selected_worker = NULL;
    if (idr_auto_command(task->command)) return 0; /* requires calibrated scheduler */

    for (int i = 0; i < pool->count; i++) {
        struct Worker *worker = &pool->workers[i];
        int active = 0;

        for (int j = 0; j < registry->count; j++) {
            if (registry->workers[j].worker.id == worker->id) {
                active = (registry->workers[j].status == WORKER_ACTIVE);
                break;
            }
        }

        if (!active) {
            continue;
        }

        if (!idr_worker_task_compatible(worker, task) ||
            !task_fits_worker(task, &worker->resources)) {
            continue;
        }

        if (*selected_worker == NULL ||
            worker->resources.available_cpu_percent >
            (*selected_worker)->resources.available_cpu_percent) {
            *selected_worker = worker;
        }
    }

    return *selected_worker != NULL;
}