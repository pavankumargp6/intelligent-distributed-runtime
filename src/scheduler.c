#include <stddef.h>
#include <limits.h>
#include <time.h>
#include "log.h"

#include "scheduler.h"
#include "workload_routing.h"
#include "device_cost.h"

uint64_t scheduler_auto_service(const struct Scheduler *s,const struct Task *task,int cuda)
{
    const struct IdrAutoRow *r=idr_auto_lookup(&s->auto_profile,task,cuda);
    if (!r) return 0;
    return idr_auto_service(s->auto_policy,r,&s->auto_estimates[r-s->auto_profile.rows]);
}

const struct IdrAutoEstimate *scheduler_auto_complete(struct Scheduler *s,const struct Task *task,
                                                      uint64_t elapsed_us)
{
    if (!s || !idr_auto_learns(s->auto_policy) || task->attempt!=1 ||
        task->state!=TASK_COMPLETED || task->exit_status!=0 || !task->auto_prediction_us ||
        !task->metrics.start_time || !elapsed_us) return NULL;
    const struct IdrAutoRow *r=idr_auto_lookup(&s->auto_profile,task,task->auto_backend_cuda);
    if (!r) return NULL;
    struct IdrAutoEstimate *e=&s->auto_estimates[r-s->auto_profile.rows];
    return idr_auto_observe(e,idr_auto_prior(r),elapsed_us)?e:NULL;
}

static int busy_delay(const struct Scheduler *s,int worker,double now,uint64_t *wait)
{
    if (!s->inflight) return 0;
    /* Dedicated workers reserve exactly one slot. Unknown/overrun service
     * is not a reason to block another idle worker. */
    for (size_t i=0;i<s->inflight->capacity;i++) {
        const struct InFlightEntry *e=&s->inflight->entries[i];
        if (e->in_use && e->worker_id==worker)
            return idr_auto_remaining(e->task.auto_prediction_us,e->task.metrics.start_time,now,wait);
    }
    return 0;
}

/* Rank compatible live workers by prospective finish. The winner may be
 * busy; in that case no slot is reserved and the task stays in the central
 * queue. There is no speculative dispatch or per-worker queued assignment. */
static uint64_t decision_ns(clockid_t clock)
{
    struct timespec ts;
    if (clock_gettime(clock,&ts) != 0) return 0;
    return (uint64_t)ts.tv_sec*1000000000ULL+(uint64_t)ts.tv_nsec;
}

/* Bounded research trace: no allocation or logging within the measured scan.
 * An overflow is explicitly flagged, never treated as a replayable decision. */
struct AutoCandidateAudit {
    int worker,busy;
    uint64_t wait,compute,service,score;
};

static struct Worker *best_auto_worker(struct Scheduler *s,const struct Task *task,double now)
{
    struct Worker *best=NULL, *draws[2]={NULL,NULL};
    uint64_t best_us=0, ranks[2]={0,0};
    int occupied[2]={0,0};
    enum IdrAutoPolicy policy=s->auto_policy;
    struct AutoCandidateAudit audit[128];
    unsigned eligible=0;
    int trace=s->auto_decision_trace;
    uint64_t cpu_start=trace?decision_ns(CLOCK_PROCESS_CPUTIME_ID):0;
    uint64_t start=trace?decision_ns(CLOCK_MONOTONIC):0;
    for (int i=0;i<s->worker_pool->count;i++) {
        struct Worker *w=&s->worker_pool->workers[i];
        if (!is_worker_live(s->registry,w->id) ||
            !idr_worker_task_compatible(w,task) || !task_fits_worker(task,&w->resources)) continue;
        int cuda=w->cuda_workload_path[0]!=0;
        if ((policy==IDR_AUTO_FORCED_CPU && cuda) ||
            (policy==IDR_AUTO_FORCED_CUDA && !cuda)) continue;
        uint64_t wait=0;
        int busy=worker_running_tasks(s->registry,w->id)!=0;
        if (busy && (policy==IDR_AUTO_IDLE_STATIC || policy==IDR_AUTO_FIRST_FIT ||
                     !busy_delay(s,w->id,now,&wait))) continue;
        const struct IdrAutoRow *r=idr_auto_lookup(&s->auto_profile,task,w->cuda_workload_path[0]!=0);
        if (!r) continue;
        uint64_t service=scheduler_auto_service(s,task,cuda);
        if (policy==IDR_AUTO_SAMPLED_LEAST_OCCUPIED) {
            if (trace) {
                if (eligible<128) audit[eligible]=(struct AutoCandidateAudit){w->id,busy,wait,r->compute_us,service,0};
                eligible++;
            }
            for (unsigned d=0;d<2;d++) {
                uint64_t rank=idr_auto_draw_rank(s->auto_sample_seed,task->id,w->id,d);
                if (!draws[d] || rank<ranks[d] || (rank==ranks[d] && w->id<draws[d]->id)) {
                    draws[d]=w; ranks[d]=rank; occupied[d]=busy;
                }
            }
            continue;
        }
        struct IdrDeviceCandidate c={.eligible=service!=0,.queue_us=wait,.compute_us=service};
        if (policy==IDR_AUTO_FIRST_FIT) c.queue_us=c.compute_us=0;
        /* Rank by compute alone; the frozen full service estimate still
         * governs busy eligibility and forecast expiration for all variants. */
        if (policy==IDR_AUTO_COMPUTE_ONLY) { c.queue_us=0; c.compute_us=r->compute_us; }
        uint64_t us;
        if (!idr_device_score(&c,&us)) continue;
        if (trace) {
            if (eligible<128) audit[eligible]=(struct AutoCandidateAudit){w->id,busy,wait,r->compute_us,service,us};
            eligible++;
        }
        if (!best || us<best_us || (us==best_us && w->id<best->id)) {best=w;best_us=us;}
    }
    if (policy==IDR_AUTO_SAMPLED_LEAST_OCCUPIED)
        best=draws[0] && occupied[0]<=occupied[1]?draws[0]:draws[1];
    if (trace) {
        uint64_t end=decision_ns(CLOCK_MONOTONIC);
        uint64_t cpu_end=decision_ns(CLOCK_PROCESS_CPUTIME_ID);
        unsigned long long id=++s->auto_decision_id;
        log_info("auto_decision","decision=%llu pull=%llu task=%d scanned=%d eligible=%u winner=%d elapsed_ns=%llu cpu_ns=%llu clock_ok=%d",
            id,(unsigned long long)s->auto_pull_id,task->id,s->worker_pool->count,eligible,best?best->id:0,
            (unsigned long long)(end-start),(unsigned long long)(cpu_end-cpu_start),
            start!=0 && end>=start && cpu_start!=0 && cpu_end>=cpu_start);
        for (unsigned i=0;i<eligible && i<128;i++) {
            const struct AutoCandidateAudit *a=&audit[i];
            log_info("auto_candidate","decision=%llu worker=%d busy=%d wait_us=%llu compute_us=%llu service_us=%llu score_us=%llu",
                id,a->worker,a->busy,(unsigned long long)a->wait,(unsigned long long)a->compute,
                (unsigned long long)a->service,(unsigned long long)a->score);
        }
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
                                 struct Scheduler *scheduler,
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
    double now=scheduler->auto_policy==IDR_AUTO_IDLE_STATIC?0.0:get_monotonic_time();

    for (int i = 0; i < queue->count; i++)
    {
        int actual_index = (queue->front + i) % (int)queue->capacity;
        struct Task *candidate = &queue->tasks[actual_index];
        if (idr_auto_command(candidate->command)) {
            struct Worker *w=best_auto_worker(scheduler,candidate,now);
            if (w && worker_running_tasks(registry,w->id)==0 && (best_index==-1 || candidate->priority>best_priority)) {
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
                worker_can_reserve_task(registry, worker->id,candidate))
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

    if (!worker_reserve_task(registry, best_worker->id,task))
    {
        submit_task(manager, task);
        return 0;
    }

    task->epoch = worker_increment_epoch(registry, best_worker->id);
    if (task->epoch < 0)
    {
        worker_release_task(registry, best_worker->id,task->id);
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
    memset(scheduler->auto_estimates,0,sizeof(scheduler->auto_estimates));
    scheduler->auto_policy=IDR_AUTO_IDLE_STATIC;
    scheduler->auto_sample_seed=1;
    scheduler->auto_decision_trace=0;
    scheduler->auto_decision_id=scheduler->auto_pull_id=0;
    scheduler->inflight=NULL;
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
                               scheduler,
                               task,
                               selected_worker))
    {
        return 0;
    }

    return 1;
}

static int schedule_next_task_for_worker_internal(struct Scheduler *scheduler,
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
    double now=scheduler->auto_policy==IDR_AUTO_IDLE_STATIC?0.0:get_monotonic_time();

    for (int i = 0; i < queue->count; i++)
    {
        int actual_index = (queue->front + i) % (int)queue->capacity;
        struct Task *candidate = &queue->tasks[actual_index];

        if ((idr_auto_command(candidate->command) ?
             best_auto_worker(scheduler,candidate,now)==asking :
             idr_worker_task_compatible(asking,candidate)) &&
            task_fits_worker(candidate, &asking->resources) &&
            worker_can_reserve_task(scheduler->registry,asking->id,candidate))
        {
            if (best_index == -1 || candidate->priority > best_priority)
            {
                best_priority = candidate->priority;
                best_index = i;
            }
        }
    }

    if (best_index == -1) return 0;
    int reserved_id=queue->tasks[(queue->front+best_index)%(int)queue->capacity].id;
    if (!worker_reserve_task(scheduler->registry,asking->id,
        &queue->tasks[(queue->front+best_index)%(int)queue->capacity])) return 0;

    /* Stable removal keeps the remaining equal-priority tasks in FIFO order. */
    if (!task_queue_remove_at(queue, best_index, task))
    {
        worker_release_task(scheduler->registry, asking->id,reserved_id);
        return 0;
    }

    task->assigned_worker_id = asking->id;

    task->epoch = worker_increment_epoch(scheduler->registry, asking->id);
    if (task->epoch < 0)
    {
        worker_release_task(scheduler->registry, asking->id,reserved_id);
        submit_task(scheduler->manager, task);
        return 0;
    }

    *selected_worker = asking;
    return 1;
}

int schedule_next_task_for_worker(struct Scheduler *scheduler,struct Task *task,
                                  int worker_id,struct Worker **selected_worker)
{
    if (!scheduler || !scheduler->auto_decision_trace || !scheduler->manager)
        return schedule_next_task_for_worker_internal(scheduler,task,worker_id,selected_worker);
    int queued=scheduler->manager->queue.count;
    unsigned long long pull=++scheduler->auto_pull_id;
    uint64_t before=scheduler->auto_decision_id;
    int result=schedule_next_task_for_worker_internal(scheduler,task,worker_id,selected_worker);
    log_info("auto_pull","pull=%llu worker=%d queued=%d scans=%llu selected=%d",
        pull,worker_id,queued,(unsigned long long)(scheduler->auto_decision_id-before),
        result?task->id:0);
    return result;
}
