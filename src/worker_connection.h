#ifndef WORKER_CONNECTION_H
#define WORKER_CONNECTION_H

#include <stddef.h>

#include "network_protocol.h"
#include "auth.h"
#include "auth_config.h"
#include "worker.h"

/*
 * Worker connection state for persistent connections.
 *
 * Workers maintain a single persistent connection to the coordinator
 * for registration, heartbeats, task requests, task accepts, and results.
 * This reduces TCP connections from ~50 per task to ~1 per worker.
 */
struct WorkerConnection
{
    int fd;
    int connected;

    const char *host;
    int port;
    int worker_id;
    int event_dispatch;
    int event_immediate; /* active stream: no parked RPC while a result may be ready */

    /*
     * Monotonic nonce for messages whose text would otherwise be
     * identical when sent twice within one second (heartbeats and
     * task polls). The replay cache keys on the MAC, which includes
     * the timestamp and message text, so without a nonce a fast
     * worker agent would trip replay detection against itself.
     */
    unsigned long sequence;

    char signed_buffer[AUTH_MAX_SIGNED_SIZE];
    size_t signed_length;

    char response_buffer[AUTH_MAX_SIGNED_SIZE];
    char verified_buffer[AUTH_MAX_SIGNED_SIZE];
};

/*
 * Connect to the coordinator (or reuse existing connection).
 *
 * Returns 1 on success, 0 on failure.
 */
int worker_connect(struct WorkerConnection *conn,
                   const char *host,
                   int port,
                   int worker_id);

/*
 * Disconnect and clean up connection state.
 */
void worker_disconnect(struct WorkerConnection *conn);

/*
 * Check if the connection is currently connected.
 */
int worker_is_connected(struct WorkerConnection *conn);

/*
 * Register worker with the coordinator.
 * Returns 1 on success, 0 on failure.
 */
int worker_register(struct WorkerConnection *conn,
                    const struct Worker *worker,
                    int max_running_tasks);

/*
 * Send heartbeat with load info.
 * Returns 1 on success (HEARTBEAT_ACK received), 0 on transport or
 * authentication failure, and -1 when the coordinator explicitly
 * rejects the worker (unknown id, e.g. after a coordinator restart).
 */
int worker_heartbeat(struct WorkerConnection *conn,
                     const struct Worker *worker,
                     int running_tasks,
                     int max_running_tasks);

/*
 * Request a task from the coordinator.
 * Returns 1 on success, 0 on failure.
 * Sets *has_task to 1 if TASK_ASSIGN received, 0 if NO_TASK.
 */
int worker_request_task(struct WorkerConnection *conn,
                        const struct Worker *worker,
                        struct Task *task,
                        int *has_task);

/*
 * Send task accept to coordinator.
 * Returns 1 on success (TASK_ACCEPT_ACK received), 0 on failure.
 */
int worker_accept_task(struct WorkerConnection *conn,
                       const struct Worker *worker,
                       int task_id,
                       int epoch);

/*
 * Send task result to coordinator.
 * Returns 1 on success (TASK_RESULT_ACK received), 0 on failure.
 */
int worker_send_result(struct WorkerConnection *conn,
                       const struct Worker *worker,
                       const struct Task *task);

/*
 * Send a message and receive response.
 * Helper for common request/response pattern.
 */
int worker_request_response(struct WorkerConnection *conn,
                            const struct Worker *worker,
                            const char *message,
                            const char **verified_response);

#endif