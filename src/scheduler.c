#include <stddef.h>
#include <limits.h>

#include "scheduler.h"
#include "workload_routing.h"
#include "device_cost.h"

/* Select only currently live and free dedicated workers. Idle-only
 * makes this work-conserving when the faster backend is busy, and avoids
 * inventing remaining-service predictions. Ties use worker ID. */
static struct Worker *best_auto_worker(struct WorkerPool *pool,struct WorkerRegistry *registry,
                                       const struct IdrAutoProfile *profile,const struct Task *task)
{
    struct Worker *best=NULL;
    uint64_t best_us=0;
    for (int i=0;i<pool->count;i++) {
        struct Worker *w=&pool->workers[i];
        if (!is_worker_live(registry,w->id) || worker_running_tasks(registry,w->id)!=0 ||
            !idr_worker_task_compatible(w,task) || !task_fits_worker(task,&w->resources)) continue;
        const struct IdrAutoRow *r=idr_auto_lookup(profile,task,w->cuda_workload_path[0]!=0);
        if (!r) continue;
        struct IdrDeviceCandidate c={.eligible=1,.queue_us=0,
            .compute_us=r->overhead_us+r->compute_us,.transfer_us=r->transfer_us};
        uint64_t us;
        if (!idr_device_score(&c,&us)) continue;
        if (!best || us<best_us || (us==best_us && w->id<best->id)) {best=w;best_us=us;}
    }
    return best;
}

/*
 * Priority scheduling helper.
 *
 * Scans the queue for the highest-priority task that fits any
 * available worker; FIFO breaks ties. Per-client fair-share is
 * not implemented by this policy.
 *
 * Returns 1 if a task was found and dequeued, 0 otherwise.
 */
static int pick_task_by_priority(struct TaskManager *manager,
                                 struct WorkerPool *worker_pool,
                                 struct WorkerRegistry *registry,
                                 const struct IdrAutoProfile *profile,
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
        if (idr_auto_command(candidate->command)) {
            struct Worker *w=best_auto_worker(worker_pool,registry,profile,candidate);
            if (w && (best_index==-1 || candidate->priority>best_priority)) {
                best_index=i; best_priority=candidate->priority; best_worker=w;
            }
            continue;
        }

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

            if (idr_worker_task_compatible(worker, candidate) &&
                task_fits_worker(candidate, &worker->resources) &&
                worker_reserve_slot(registry, worker->id))
            {
                /*
                 * Found a viable worker. Check if this task
                 * has higher priority than our current best.
                 */
                if (best_index == -1 || candidate->priority > best_priority)
                {
                    best_priority = candidate->priority;
                    best_index = i;
                    best_worker = worker;
                }
                /* Release the slot reservation; we'll re-reserve for the chosen task */
                worker_release_slot(registry, worker->id);

                /* Since we iterate queue in FIFO order and only upgrade
                 * on strictly higher priority, the first task of a given
                 * priority wins. */
                break;
            }
        }
    }

    if (best_index == -1 || best_worker == NULL)
    {
        return 0;
    }

    /* Stable removal keeps the remaining equal-priority tasks in FIFO order. */
    if (!task_queue_remove_at(queue, best_index, task))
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
    memset(&scheduler->auto_profile,0,sizeof(scheduler->auto_profile));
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
     * Among same-priority tasks, FIFO order is preserved. If no task can be scheduled, returns 0.
     */
    if (!pick_task_by_priority(scheduler->manager,
                               scheduler->worker_pool,
                               scheduler->registry,
                               &scheduler->auto_profile,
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

    if (worker_running_tasks(scheduler->registry, asking->id)>=worker_max_running_tasks(scheduler->registry,asking->id))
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

        if ((idr_auto_command(candidate->command) ?
             best_auto_worker(scheduler->worker_pool,scheduler->registry,&scheduler->auto_profile,candidate)==asking :
             idr_worker_task_compatible(asking,candidate)) &&
            task_fits_worker(candidate, &asking->resources))
        {
            if (best_index == -1 || candidate->priority > best_priority)
            {
                best_priority = candidate->priority;
                best_index = i;
            }
        }
    }

    if (best_index == -1 || !worker_reserve_slot(scheduler->registry,asking->id)) return 0;

    /* Stable removal keeps the remaining equal-priority tasks in FIFO order. */
    if (!task_queue_remove_at(queue, best_index, task))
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
