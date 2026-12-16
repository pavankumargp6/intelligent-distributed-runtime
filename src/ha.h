#ifndef HA_H
#define HA_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <poll.h>

#include "wal.h"

#define HA_KEY_LEN 32

/* Forward declaration: Runtime is defined in runtime.h, which is
 * included by consumers; ha.h only needs the struct tag. */
struct Runtime;

/*
 * High Availability module.
 *
 * Implements a 3-node leader-follower HA with:
 * - Term-based leader election (Raft-lite)
 * - WAL replication with majority quorum
 * - Fencing tokens to prevent split-brain
 *
 * When HA is disabled (default), the coordinator runs in single-node
 * mode with no HA overhead.
 */

#define HA_STATE_FOLLOWER  0
#define HA_STATE_CANDIDATE 1
#define HA_STATE_LEADER    2

#define HA_MAX_PEERS 5

struct HaPeer
{
    int node_id;
    char host[64];
    int port;
    int fd;
    int connected;
    time_t last_contact;
    uint64_t match_lsn;    /* highest LSN known replicated */
    uint64_t next_lsn;     /* next LSN to send */
    uint64_t term;         /* peer's term (for voting) */
    int voted_for;         /* candidate this peer voted for in current term */
};

struct HaReplicationState
{
    uint64_t commit_lsn;   /* highest LSN committed (majority acked) */
    uint64_t apply_lsn;    /* highest LSN applied to state machine */
    time_t last_repl_activity;
};

struct HaContext
{
    int enabled;
    int node_id;
    int state;             /* FOLLOWER, CANDIDATE, LEADER */
    uint64_t current_term;
    int voted_for;         /* candidate voted for in current term */
    uint64_t last_lsn;     /* last LSN in local WAL */
    uint64_t last_term;    /* term of last LSN */

    struct HaPeer peers[HA_MAX_PEERS];
    int peer_count;
    int peer_port;
    int peer_fd;           /* listening socket for peer connections */

    int election_timeout_ms;
    int heartbeat_interval_ms;
    int replication_timeout_ms;
    int max_entries_per_msg;
    int quorum;

    time_t election_deadline;
    time_t last_heartbeat_sent;

    struct HaReplicationState repl;

    /*
     * Fencing: every task dispatch carries (leader_term, leader_id).
     * Workers and clients reject messages from stale leaders.
     */
    uint64_t leader_id;
    uint64_t leader_term;

    /*
     * WAL reference for replication.
     */
    struct Wal *wal;

    /*
     * Base path of the local WAL. wal_foreach_record takes the
     * base path (not the Wal struct), and the coordinator's WAL
     * base path lives on the Runtime, so track it here as set by
     * ha_init() from the normal coordinator configuration.
     */
    char wal_base_path[1024];

    /*
     * Pending records staged to WAL but not yet acknowledged by
     * a quorum. Used for the leader-follower durability gate:
     * records stay pending until majority replication confirms.
     */
    uint64_t pending_lsn_begin;
    uint64_t pending_lsn_end;
    time_t pending_since;

    /*
     * B2: HKDF-derived per-plane keys.
     * peer_key: used for HA peer-to-peer authentication
     * worker_key: for worker coordination (if needed by HA)
     * client_key: for client-facing operations (if needed by HA)
     */
    unsigned char peer_key[HA_KEY_LEN];
    unsigned char worker_key[HA_KEY_LEN];
    unsigned char client_key[HA_KEY_LEN];

    /*
     * B5: Commit callback for unblocking pending SUBMIT ACKs.
     * Called when commit_lsn advances.
     */
    void (*commit_callback)(void *arg, uint64_t new_commit_lsn);
    void *commit_callback_arg;
};

/*
 * Called by the coordinator after a batch of WAL records has been
 * appended and flushed. If this node is the leader, replicate the
 * new range to followers; returns immediately (async replication).
 *
 * The last_lsn parameter is the coordinator WAL's next_lsn - 1.
 */
void ha_on_wal_appended(struct HaContext *ha, uint64_t last_lsn);

/*
 * Initialize HA context.
 * Returns 1 on success, 0 on failure.
 *
 * wal_base_path is the base path of the local WAL segments
 * (IDR_WAL_PATH). It is used to read records for replication
 * (wal_foreach_record) and to append replicated records on
 * followers (wal_append_typed via the open Wal). wal may be
 * NULL when the caller will set ha->wal later.
 */
int ha_init(struct HaContext *ha,
            struct Wal *wal,
            const char *wal_base_path,
            const char *bind_addr,
            int peer_port,
            int node_id,
            const char *peers_csv,
            int election_timeout_ms,
            int heartbeat_interval_ms,
            int replication_timeout_ms,
            int max_entries_per_msg,
            int quorum);

/*
 * Start HA listener and connect to peers.
 * Returns 1 on success.
 */
int ha_start(struct HaContext *ha);

/*
 * Stop HA and clean up.
 */
void ha_stop(struct HaContext *ha);

/*
 * Main HA event loop iteration.
 * Returns 1 to continue, 0 to stop.
 */
int ha_poll(struct HaContext *ha, int timeout_ms);

/*
 * Called when local WAL advances (new records appended).
 * Triggers replication to followers if leader.
 */
void ha_wal_advanced(struct HaContext *ha, uint64_t new_lsn);

/*
 * Check if this node is the leader.
 */
int ha_is_leader(const struct HaContext *ha);

/*
 * Get current leader term and ID for fencing.
 * Returns 1 if leader info is valid.
 */
int ha_get_leader_info(const struct HaContext *ha,
                       uint64_t *leader_id,
                       uint64_t *leader_term);

/*
 * Validate a fencing token from a worker/client message.
 * Returns 1 if token is valid (matches current leader), 0 if stale.
 */
int ha_validate_fence(const struct HaContext *ha,
                      uint64_t msg_leader_id,
                      uint64_t msg_leader_term);

/*
 * Get HA state as string for metrics.
 */
const char *ha_state_str(int state);

/*
 * Force stepping down (for testing or manual intervention).
 */
void ha_stepdown(struct HaContext *ha, uint64_t new_leader_id, uint64_t new_term);

/*
 * Seed HA log state from the local WAL at startup.
 * Called by the coordinator after recovery. Sets last_lsn from
 * wal->next_lsn - 1 (or 0 when empty).
 */
void ha_seed_from_wal(struct HaContext *ha, struct Wal *wal);

/*
 * Returns the highest commit-advancing LSN (majority-acked).
 */
uint64_t ha_commit_lsn(const struct HaContext *ha);

/*
 * Check if leader has quorum (majority of peers reachable and replicating).
 * Returns 1 if quorum is maintained, 0 if lost.
 */
int ha_has_quorum(const struct HaContext *ha);

/*
 * Check if a specific LSN has been committed (majority acked).
 * Returns 1 if LSN <= commit_lsn, 0 otherwise.
 */
int ha_is_lsn_committed(const struct HaContext *ha, uint64_t lsn);

/*
 * Register a callback for when commit_lsn advances.
 * Used by coordinator to unblock pending SUBMIT ACKs.
 * Callback signature: void (*callback)(void *arg, uint64_t new_commit_lsn)
 */
void ha_set_commit_callback(struct HaContext *ha,
                            void (*callback)(void *arg, uint64_t new_commit_lsn),
                            void *arg);

#endif