#include <stddef.h>
#include <limits.h>

#include "scheduler.h"

/*
 * Fair-share scheduling helper.
 *
 * Scans the queue for the highest-priority task that fits any
 * available worker. Implements a simple priority + fair-share
 * strategy: tasks with higher priority are preferred; among tasks
 * of equal priority, we favor those from clients with fewer
 * pending tasks (future enhancement).
 *
 * Returns 1 if a task was found and dequeued, 0 otherwise.
 */
static int pick_task_by_priority(struct TaskManager *manager,
                                 struct WorkerPool *worker_pool,
                                 struct WorkerRegistry *registry,
                                 struct Task *task,
                                 struct Worker **selected_worker)
{
    if (manager == NULL || worker_pool == NULL || registry == NULL ||
        task == NULL || selected_worker == NULL)
    {
        return 0;
    }

    struct TaskQueue *queue = &manager->queue;

    if (queue->count == 0)
    {
        return 0;
    }

    /* Track the best candidate: highest priority, then first in queue */
    int best_index = -1;
    int best_priority = INT_MIN;
    struct Worker *best_worker = NULL;

    for (int i = 0; i < queue->count; i++)
    {
        int actual_index = (queue->front + i) % (int)queue->capacity;
        struct Task *candidate = &queue->tasks[actual_index];

        /*
         * Find a worker that can run this task and has available slots.
         */
        for (int w = 0; w < worker_pool->count; w++)
        {
            struct Worker *worker = &worker_pool->workers[w];

            if (!is_worker_live(registry, worker->id))
            {
                continue;
            }

            if (task_fits_worker(candidate, &worker->resources) &&
                worker_reserve_slot(registry, worker->id))
            {
                /*
                 * Found a viable worker. Check if this task
                 * has higher priority than our current best.
                 */
                if (candidate->priority > best_priority)
                {
                    best_priority = candidate->priority;
                    best_index = actual_index;
                    best_worker = worker;
                }
                else if (candidate->priority == best_priority &&
                         best_index != -1)
                {
                    /* Tie-break: favor the task that's been waiting longer
                     * (smaller queue index = closer to front). */
                    {
                        size_t range = (best_index - queue->front + queue->capacity) % queue->capacity;
                        if (i < (int)range)
                        {
                            best_index = actual_index;
                            best_worker = worker;
                        }
                    }
                }

                /* Release the slot reservation; we'll re-reserve for the chosen task */
                worker_release_slot(registry, worker->id);

                /* Since we iterate queue in FIFO order and only upgrade
                 * on strictly higher priority, the first task of a given
                 * priority wins. This provides fair-share within priority. */
                break;
            }
        }
    }

    if (best_index == -1 || best_worker == NULL)
    {
        return 0;
    }

    /*
     * Move the selected task to the front of the queue and dequeue it.
     * This is O(1) by swapping with the front element.
     */
    if (best_index != queue->front)
    {
        struct Task temp = queue->tasks[queue->front];
        queue->tasks[queue->front] = queue->tasks[best_index];
        queue->tasks[best_index] = temp;
    }

    if (!dequeue_task(queue, task))
    {
        return 0;
    }

    task->assigned_worker_id = best_worker->id;

    if (!worker_reserve_slot(registry, best_worker->id))
    {
        submit_task(manager, task);
        return 0;
    }

    task->epoch = worker_increment_epoch(registry, best_worker->id);
    if (task->epoch < 0)
    {
        worker_release_slot(registry, best_worker->id);
        submit_task(manager, task);
        return 0;
    }

    *selected_worker = best_worker;
    return 1;
}

void initialize_scheduler(struct Scheduler *scheduler,
                          struct TaskManager *manager,
                          struct WorkerPool *worker_pool)
{
    if (scheduler == NULL)
    {
        return;
    }

    scheduler->manager = manager;
    scheduler->worker_pool = worker_pool;
    scheduler->registry = NULL;
}

int schedule_next_task(struct Scheduler *scheduler,
                       struct Task *task,
                       struct Worker **selected_worker)
{
    if (scheduler == NULL ||
        scheduler->manager == NULL ||
        scheduler->worker_pool == NULL ||
        scheduler->registry == NULL ||
        task == NULL ||
        selected_worker == NULL)
    {
        return 0;
    }

    /*
     * Pick the highest-priority task that fits any available worker.
     * This implements fair-share: among same-priority tasks, FIFO order
     * is preserved. If no task can be scheduled, returns 0.
     */
    if (!pick_task_by_priority(scheduler->manager,
                               scheduler->worker_pool,
                               scheduler->registry,
                               task,
                               selected_worker))
    {
        return 0;
    }

    return 1;
}

int schedule_next_task_for_worker(struct Scheduler *scheduler,
                                  struct Task *task,
                                  int worker_id,
                                  struct Worker **selected_worker)
{
    if (scheduler == NULL ||
        scheduler->manager == NULL ||
        scheduler->worker_pool == NULL ||
        scheduler->registry == NULL ||
        task == NULL ||
        selected_worker == NULL ||
        worker_id <= 0)
    {
        return 0;
    }

    *selected_worker = NULL;

    struct Worker *asking = NULL;

    for (int i = 0; i < scheduler->worker_pool->count; i++)
    {
        if (scheduler->worker_pool->workers[i].id == worker_id)
        {
            asking = &scheduler->worker_pool->workers[i];
            break;
        }
    }

    if (asking == NULL || !is_worker_live(scheduler->registry, worker_id))
    {
        return 0;
    }

    struct TaskQueue *queue = &scheduler->manager->queue;

    if (queue->count == 0)
    {
        return 0;
    }

    if (!worker_reserve_slot(scheduler->registry, asking->id))
    {
        return 0;
    }

    /*
     * Scan the queue for the highest-priority task that fits
     * this specific worker. This implements priority scheduling
     * per-worker while preserving FIFO order within same priority.
     */
    int best_index = -1;
    int best_priority = INT_MIN;

    for (int i = 0; i < queue->count; i++)
    {
        int actual_index = (queue->front + i) % (int)queue->capacity;
        struct Task *candidate = &queue->tasks[actual_index];

        if (task_fits_worker(candidate, &asking->resources))
        {
            if (candidate->priority > best_priority)
            {
                best_priority = candidate->priority;
                best_index = actual_index;
            }
            else if (candidate->priority == best_priority && best_index != -1)
            {
                /* Tie-break: favor the task that's been waiting longer */
                {
                    size_t range = (best_index - queue->front + queue->capacity) % queue->capacity;
                    if (i < (int)range)
                    {
                        best_index = actual_index;
                    }
                }
            }
        }
    }

    if (best_index == -1)
    {
        worker_release_slot(scheduler->registry, asking->id);
        return 0;
    }

    /*
     * Move the selected task to the front of the queue and dequeue it.
     * This is O(1) by swapping with the front element.
     */
    if (best_index != queue->front)
    {
        struct Task temp = queue->tasks[queue->front];
        queue->tasks[queue->front] = queue->tasks[best_index];
        queue->tasks[best_index] = temp;
    }

    if (!dequeue_task(queue, task))
    {
        worker_release_slot(scheduler->registry, asking->id);
        return 0;
    }

    task->assigned_worker_id = asking->id;

    task->epoch = worker_increment_epoch(scheduler->registry, asking->id);
    if (task->epoch < 0)
    {
        worker_release_slot(scheduler->registry, asking->id);
        submit_task(scheduler->manager, task);
        return 0;
    }

    *selected_worker = asking;
    return 1;
}
