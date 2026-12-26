#ifndef CONNECTION_POOL_H
#define CONNECTION_POOL_H

#include <time.h>
#include <poll.h>

#include "network_protocol.h"
#include "auth.h"
#include "event_dispatch.h"
#include "tls.h"

#define CONNECTION_IDLE_TIMEOUT_SECONDS 5

typedef enum
{
    CONN_ROLE_UNSET = 0,
    CONN_ROLE_WORKER,
    CONN_ROLE_CLIENT
} ConnRole;

struct Connection
{
    int fd;

    /*
     * Read buffer for framed messages (may contain pipelined bytes). Layout:
     *   bytes [0..3]        4-byte network-order length
     *   bytes [4..4+len-1]  payload
     *   subsequent bytes may contain the next frame; use pool_copy_payload
     *   for a NUL-terminated copy of the first payload.
     */
    char buffer[4 + NETWORK_MAX_MESSAGE_SIZE + 1];
    size_t received;
    size_t expected;

    /*
     * Outbound bytes. Filled by pool_send_message and drained
     * by pool_flush across possibly several poll cycles.
     */
    char send_buffer[4 + NETWORK_MAX_MESSAGE_SIZE];
    size_t send_length;
    size_t send_offset;

    int closing_after_flush;

    time_t last_activity;

    /*
     * Correlation ID assigned by the coordinator when the
     * connection is accepted. Logged as "corr" on every event
     * emitted while handling this connection.
     */
    unsigned long corr_id;

    /*
     * Authentication state for the peer on this connection.
     *
     * peer_role is set only after successful MAC verification
     * of the request (or, in insecure mode, after the message
     * type is identified). Response signing uses
     * response_secret and response_direction; when
     * response_secret is NULL, pool_send_message sends the
     * response unmodified.
     *
     * A persistent connection carries requests from the same peer role.
     */
    ConnRole peer_role;
    const char *response_secret;
    AuthDirection response_direction;
    char response_nonce[IDR_EVENT_NONCE_LEN+1];
    int wait_worker_id;
    uint64_t wait_deadline_ms;
    uint64_t wait_generation;

#if IDR_TLS_MBEDTLS
    struct TlsContext *tls_ctx;       /* TLS context for encrypted connection */
    int tls_handshake_done;           /* Has TLS handshake been completed? */
#endif
};

struct ConnectionPool
{
    struct Connection *conns;
    size_t capacity;
    int count;
};

int pool_init(struct ConnectionPool *pool, size_t capacity);

void pool_destroy(struct ConnectionPool *pool);

int pool_add(struct ConnectionPool *pool, int fd);

void pool_remove(struct ConnectionPool *pool, int index);

/* Return 1 for a complete frame, 0 for incomplete/would-block, -1 for error. */
int pool_step(struct Connection *conn);

/* Copy a complete payload and append NUL, preserving pipelined bytes. */
int pool_copy_payload(const struct Connection *conn, char *out, size_t capacity);

/*
 * Drop the complete message returned by the last successful
 * pool_step, shift any pipelined bytes to the front of the
 * buffer, and parse the next frame header when possible.
 *
 * Returns 1 on success,
 * 0 when the next frame declares an oversized payload.
 */
int pool_consume_message(struct Connection *conn);

/*
 * Queue a response on the connection and try to send it now.
 *
 * If conn->response_secret is non-NULL, the message is first
 * signed with HMAC-SHA256 using the given secret and
 * direction, with the signer role fixed at
 * AUTH_ROLE_COORDINATOR. Otherwise the message is sent
 * unmodified. In both cases the framed bytes are appended to
 * the send buffer and pool_flush is called.
 *
 * Returns 1 on success, 0 on error; the caller should remove
 * the connection.
 */
int pool_send_message(struct Connection *conn, const char *message);

/*
 * Queue a response without flushing it.
 *
 * Used by the coordinator's group-commit path: WAL-backed
 * responses are queued while records are staged, and the event
 * loop flushes the WAL batch once per iteration before calling
 * pool_flush on the connections, so an acknowledgement is never
 * sent before its record is durable.
 *
 * Returns 1 on success, 0 on error. A connection can hold at
 * most one queued response.
 */
int pool_queue_message(struct Connection *conn, const char *message);

int pool_flush(struct Connection *conn);

int pool_expire_idle(struct ConnectionPool *pool);

/*
 * Fill pollfds starting at index 0 with every open connection.
 * Returns the number of entries written; the caller adds its own
 * listener descriptors separately.
 */
int pool_build_pollfds(struct ConnectionPool *pool,
                       struct pollfd *pollfds,
                       int capacity);

#endif