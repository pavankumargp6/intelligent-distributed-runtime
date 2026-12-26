#ifndef COORDINATOR_HANDLERS_H
#define COORDINATOR_HANDLERS_H

/* Forward declarations to avoid circular includes */
struct Runtime;
struct InFlightTable;
struct Connection;

int coordinator_handle_submit(struct Runtime *runtime,
                              struct InFlightTable *table,
                              struct Connection *conn,
                              const char *message);

int coordinator_handle_task_request(struct Runtime *runtime,
                                    struct InFlightTable *table,
                                    struct Connection *conn,
                                    const char *message);

/* Returns 2 only when defer_empty is true and no compatible lease exists. */
int coordinator_try_task_request(struct Runtime *runtime,struct InFlightTable *table,
                                 struct Connection *conn,const char *message,int defer_empty);

int coordinator_handle_task_accept(struct Runtime *runtime,
                                   struct InFlightTable *table,
                                   struct Connection *conn,
                                   const char *message);

int coordinator_handle_task_result(struct Runtime *runtime,
                                   struct InFlightTable *table,
                                   struct Connection *conn,
                                   const char *message);

int coordinator_handle_query(struct Runtime *runtime,
                             struct InFlightTable *table,
                             struct Connection *conn,
                             const char *message);

int coordinator_handle_status(struct Runtime *runtime,
                              struct InFlightTable *table,
                              struct Connection *conn);

int coordinator_reap_dead_worker_tasks(struct Runtime *runtime,
                                       struct InFlightTable *table);

int coordinator_reap_unaccepted_tasks(struct Runtime *runtime,
                                      struct InFlightTable *table);

/* Milestone H.2 */
int coordinator_reap_worker_tasks(struct Runtime *runtime,
                                  struct InFlightTable *table,
                                  int worker_id);

int coordinator_handle_metrics(struct Runtime *runtime,
                               struct InFlightTable *table,
                               struct Connection *conn);

/*
 * Phase 5 administrative handlers.
 */

/* List registered workers with status, load, capacity, and epoch. */
int coordinator_handle_workers(struct Runtime *runtime,
                               struct Connection *conn);

/* List queued and in-flight tasks. */
int coordinator_handle_tasks(struct Runtime *runtime,
                             struct InFlightTable *table,
                             struct Connection *conn);

/* Enable (enable=1) or clear (enable=0) draining mode. */
int coordinator_handle_drain(struct Runtime *runtime,
                             struct Connection *conn,
                             int enable);

/* Force a WAL snapshot and segment rotation now. */
int coordinator_handle_snapshot(struct Runtime *runtime,
                                struct InFlightTable *table,
                                struct Connection *conn);

/*
 * Phase 6 High Availability: report election state, current
 * leader, and replication progress.
 */
int coordinator_handle_ha_status(struct Runtime *runtime,
                                 struct Connection *conn);

#endif
