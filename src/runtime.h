#ifndef RUNTIME_H
#define RUNTIME_H

#include "task_manager.h"
#include "scheduler.h"
#include "worker_pool.h"
#include "task_executor.h"
#include "task_metrics.h"
#include "runtime_stats.h"
#include "worker_registry.h"
#include "wal.h"

/* HA context (Phase 6). Forward-declared here; ha.h includes this
 * header indirectly only through completed definitions. */
struct HaContext;

/*
 * Top-level controller for the
 * Intelligent Distributed Runtime.
 */
struct Runtime
{
    struct TaskManager *task_manager;

    struct Scheduler *scheduler;

    struct WorkerPool *worker_pool;

    /*
     * Registry of workers known
     * to the runtime.
     */
    struct WorkerRegistry registry;

    /*
     * Runtime-wide performance statistics.
     */
    struct RuntimeStats stats;

    /*
     * Write-ahead log for task submissions and results.
     * Opened by start_runtime_server; -1 fd means no
     * persistence (submissions are queued but not durable).
     */
    struct Wal wal;

    /*
     * High-availability context (Phase 6). NULL in single-node
     * mode (IDR_HA_ENABLED=0, the default). When HA is enabled and
     * this node is not the leader, the coordinator rejects SUBMITs
     * and dispatches with HA_REDIRECT (carrying the current leader,
     * when known) and still serves read-only queries.
     */
    struct HaContext *ha;

    /*
     * Operability state (Phase 5).
     *
     * draining is set by DRAIN over the admin channel or by a
     * shutdown signal. While set, new SUBMIT messages are
     * rejected with SUBMIT_REJECT and readiness probes fail.
     *
     * ready is set once recovery has completed and the WAL is
     * appendable. It never goes back to 0 except at shutdown.
     */
    int draining;
    int ready;

    /*
     * B5: Pending SUBMIT tracking for HA quorum ACK.
     * When HA is enabled, SUBMIT ACK is sent only after quorum commits.
     */
    struct PendingSubmit {
        int task_id;
        uint64_t lsn;
        struct Connection *conn;
        int high_water;
        time_t submitted_at;
    } pending_submits[32];
    int pending_submit_count;
};

int runtime_submit_task(struct Runtime *runtime,
                        struct Task *task);

int runtime_run_next_task(struct Runtime *runtime);

void initialize_runtime(struct Runtime *runtime,
                        struct TaskManager *task_manager,
                        struct Scheduler *scheduler,
                        struct WorkerPool *worker_pool);

int runtime_register_worker(
    struct Runtime *runtime,
    struct Worker *worker);

#endif
