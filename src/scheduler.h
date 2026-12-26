#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "task_manager.h"
#include "worker_pool.h"
#include "worker_registry.h"
#include "auto_adaptive.h"
#include "coordinator_tasks.h"

struct Scheduler
{
    struct TaskManager *manager;

    struct WorkerPool *worker_pool;
    struct WorkerRegistry *registry;
    struct IdrAutoProfile auto_profile;
    enum IdrAutoPolicy auto_policy;
    uint64_t auto_sample_seed;
    int auto_decision_trace;
    uint64_t auto_decision_id, auto_pull_id;
    struct IdrAutoEstimate auto_estimates[IDR_AUTO_MAX_ROWS];
    /* Borrowed only while the TCP coordinator event loop is active. */
    const struct InFlightTable *inflight;
};

void initialize_scheduler(struct Scheduler *scheduler,
                          struct TaskManager *manager,
                          struct WorkerPool *worker_pool);

uint64_t scheduler_auto_service(const struct Scheduler *s,const struct Task *task,int cuda);
const struct IdrAutoEstimate *scheduler_auto_complete(struct Scheduler *s,const struct Task *task,
                                                      uint64_t elapsed_us);

int schedule_next_task(struct Scheduler *scheduler,
                       struct Task *task,
                       struct Worker **selected_worker);


/*
 * Pick the next queued task that a specific worker can run.
 *
 * Used by the coordinator when a worker asks for work:
 * the asking worker is the only one we can reply to,
 * so selection is scoped to it rather than global-best.
 *
 * Returns 1 and sets *selected_worker when a task was
 * assigned. Returns 0 otherwise — no queued task, worker
 * not present, worker not live, or the head of the queue
 * does not fit this worker (in which case the task is
 * requeued).
 */
int schedule_next_task_for_worker(struct Scheduler *scheduler,
                                  struct Task *task,
                                  int worker_id,
                                  struct Worker **selected_worker);
#endif
