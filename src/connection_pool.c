#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>

#include "connection_pool.h"
#include "auth.h"
#include "log.h"

int pool_init(struct ConnectionPool *pool, size_t capacity)
{
    if (pool == NULL || capacity == 0)
    {
        return 0;
    }

    pool->conns = calloc(capacity, sizeof(struct Connection));
    if (pool->conns == NULL)
    {
        pool->capacity = 0;
        pool->count = 0;
        return 0;
    }

    pool->capacity = capacity;
    pool->count = 0;

    for (size_t i = 0; i < capacity; i++)
    {
        pool->conns[i].fd = -1;
    }

    return 1;
}

void pool_destroy(struct ConnectionPool *pool)
{
    if (pool == NULL)
    {
        return;
    }

    for (size_t i = 0; i < pool->capacity; i++)
    {
        if (pool->conns[i].fd >= 0)
        {
            close(pool->conns[i].fd);
        }
    }

    free(pool->conns);
    pool->conns = NULL;
    pool->capacity = 0;
    pool->count = 0;
}

int pool_add(struct ConnectionPool *pool, int fd)
{
    if (pool == NULL || fd < 0 || pool->conns == NULL)
    {
        return -1;
    }

    if (pool->count >= (int)pool->capacity)
    {
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        return -1;
    }

    for (size_t i = 0; i < pool->capacity; i++)
    {
        if (pool->conns[i].fd == -1)
        {
            struct Connection *c = &pool->conns[i];
            memset(c, 0, sizeof(*c));
            c->fd = fd;
            c->received = 0;
            c->expected = 0;
            c->send_length = 0;
            c->send_offset = 0;
            c->closing_after_flush = 0;
            c->last_activity = time(NULL);
            c->corr_id = 0;
            c->peer_role = CONN_ROLE_UNSET;
            c->response_secret = NULL;
            c->response_direction = AUTH_DIR_WORKER_TO_COORD;
#if IDR_TLS_MBEDTLS
            c->tls_ctx = NULL;
            c->tls_handshake_done = 0;
#endif
            pool->count++;
            return (int)i;
        }
    }

    return -1;
}

void pool_remove(struct ConnectionPool *pool, int index)
{
    if (pool == NULL ||
        index < 0 ||
        (size_t)index >= pool->capacity ||
        pool->conns == NULL)
    {
        return;
    }

    struct Connection *c = &pool->conns[index];

    if (c->fd < 0)
    {
        return;
    }
    close(c->fd);
    c->fd = -1;

#if IDR_TLS_MBEDTLS
    if (c->tls_ctx != NULL)
    {
        tls_context_free(c->tls_ctx);
        c->tls_ctx = NULL;
    }
#endif

    c->received = 0;
    c->expected = 0;
    c->send_length = 0;
    c->send_offset = 0;
    c->closing_after_flush = 0;
    c->peer_role = CONN_ROLE_UNSET;
    c->response_secret = NULL;
    c->response_nonce[0]='\0';
    c->wait_worker_id=0;
    c->wait_deadline_ms=0;
    c->wait_generation=0;
    c->response_direction = AUTH_DIR_WORKER_TO_COORD;

    if (pool->count > 0)
    {
        pool->count--;
    }
}

/* Parse the header without modifying any bytes of subsequent frames. */
static int frame_status(struct Connection *conn)
{
    if (conn->received < 4)
    {
        return 0;
    }
    if (conn->expected == 0)
    {
        uint32_t network_length;
        memcpy(&network_length, conn->buffer, sizeof(network_length));
        uint32_t payload_length = ntohl(network_length);
        if (payload_length > NETWORK_MAX_MESSAGE_SIZE)
        {
            return -1;
        }
        conn->expected = 4 + (size_t)payload_length;
    }
    return conn->received >= conn->expected;
}

int pool_step(struct Connection *conn)
{
    if (conn == NULL || conn->fd < 0)
    {
        return -1;
    }
    if (conn->closing_after_flush)
    {
        return 0;
    }

    /* Drain complete buffered frames before attempting another recv. */
    int status = frame_status(conn);
    if (status != 0)
    {
        return status;
    }
    size_t space = sizeof(conn->buffer) - 1 - conn->received;
    if (space == 0)
    {
        return -1;
    }
    ssize_t n;
#if IDR_TLS_MBEDTLS
    if (conn->tls_ctx != NULL && conn->tls_handshake_done)
    {
        n = tls_read(conn->tls_ctx, conn->buffer + conn->received, space);
    }
    else
#endif
    {
        n = recv(conn->fd, conn->buffer + conn->received, space, 0);
    }
    if (n == 0)
    {
        return -1;
    }
    if (n < 0)
    {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        {
            return 0;
        }
        return -1;
    }
    conn->received += (size_t)n;
    conn->buffer[conn->received] = '\0';
    conn->last_activity = time(NULL);
    return frame_status(conn);
}

int pool_copy_payload(const struct Connection *conn, char *out, size_t capacity)
{
    if (conn == NULL || out == NULL || conn->expected < 4 ||
        conn->expected > conn->received ||
        conn->expected > 4 + NETWORK_MAX_MESSAGE_SIZE ||
        capacity <= conn->expected - 4)
    {
        return 0;
    }
    size_t length = conn->expected - 4;
    memcpy(out, conn->buffer + 4, length);
    out[length] = '\0';
    return 1;
}

int pool_consume_message(struct Connection *conn)
{
    if (conn == NULL || conn->fd < 0)
    {
        return 0;
    }

    if (conn->expected == 0 || conn->received < conn->expected)
    {
        return 0;
    }

    /*
     * Drop the frame that was just handled and keep any
     * pipelined bytes that arrived with it. The next frame
     * header is parsed here so the caller can keep pulling
     * complete messages out of the buffer without waiting
     * for another poll event.
     */
    size_t remaining = conn->received - conn->expected;

    if (remaining > 0)
    {
        memmove(conn->buffer,
                conn->buffer + conn->expected,
                remaining);
    }

    conn->received = remaining;
    conn->expected = 0;

    if (conn->received >= 4)
    {
        uint32_t network_length = 0;
        memcpy(&network_length, conn->buffer, 4);
        uint32_t payload_length = ntohl(network_length);

        if (payload_length > NETWORK_MAX_MESSAGE_SIZE)
        {
            return 0;
        }

        conn->expected = 4 + (size_t)payload_length;
    }

    conn->buffer[conn->received] = '\0';
    return 1;
}

int pool_queue_message(struct Connection *conn, const char *message)
{
    if (conn == NULL || conn->fd < 0 || message == NULL)
    {
        return 0;
    }

    if (conn->send_offset < conn->send_length)
    {
        log_warn("pool_send_while_pending",
                 "Connection already has %zu bytes pending",
                 conn->send_length - conn->send_offset);
        return 0;
    }

    /*
     * Sign the message if we have a response secret on this
     * connection. The signer role is always the coordinator
     * for outbound responses.
     */
    char signed_buf[AUTH_MAX_SIGNED_SIZE];
    const char *to_send = message;

    if (conn->response_secret != NULL)
    {
        char correlated[AUTH_MAX_SIGNED_SIZE];
        if (conn->response_nonce[0]) {
            if (!idr_event_wrap(message,conn->response_nonce,correlated,sizeof correlated))
                return 0;
            to_send=correlated;
        }
        AuthResult r = auth_sign(conn->response_secret,
                                 conn->response_direction,
                                 AUTH_ROLE_COORDINATOR,
                                 to_send,
                                 signed_buf,
                                 sizeof(signed_buf));

        if (r != AUTH_OK)
        {
            log_warn("response_sign_failed",
                     "auth_sign failed: %s",
                     auth_result_name(r));
            return 0;
        }

        to_send = signed_buf;
    }

    size_t message_length = strlen(to_send);

    if (message_length > NETWORK_MAX_MESSAGE_SIZE)
    {
        return 0;
    }

    uint32_t network_length = htonl((uint32_t)message_length);

    memcpy(conn->send_buffer, &network_length, 4);
    memcpy(conn->send_buffer + 4, to_send, message_length);

    conn->send_length = 4 + message_length;
    conn->send_offset = 0;

    return 1;
}

int pool_send_message(struct Connection *conn, const char *message)
{
    if (!pool_queue_message(conn, message))
    {
        return 0;
    }

    return pool_flush(conn);
}

int pool_flush(struct Connection *conn)
{
    if (conn == NULL || conn->fd < 0)
    {
        return 0;
    }

    while (conn->send_offset < conn->send_length)
    {
        ssize_t n = 0;

#if IDR_TLS_MBEDTLS
        if (conn->tls_ctx != NULL && conn->tls_handshake_done)
        {
            n = tls_write(conn->tls_ctx,
                          conn->send_buffer + conn->send_offset,
                          conn->send_length - conn->send_offset);
        }
        else
#endif
        {
            n = send(conn->fd,
                     conn->send_buffer + conn->send_offset,
                     conn->send_length - conn->send_offset,
                     MSG_NOSIGNAL);
        }

        if (n > 0)
        {
            conn->send_offset += (size_t)n;
            continue;
        }

        if (n == 0)
        {
            return 0;
        }

        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            return 1;
        }

        if (errno == EINTR)
        {
            continue;
        }

        return 0;
    }

    return 1;
}

int pool_expire_idle(struct ConnectionPool *pool)
{
    if (pool == NULL || pool->conns == NULL)
    {
        return 0;
    }

    time_t now = time(NULL);
    int expired = 0;

    for (size_t i = 0; i < pool->capacity; i++)
    {
        struct Connection *c = &pool->conns[i];

        if (c->fd < 0)
        {
            continue;
        }

        double elapsed = difftime(now, c->last_activity);

        if (elapsed > CONNECTION_IDLE_TIMEOUT_SECONDS)
        {
            pool_remove(pool, (int)i);
            expired++;
        }
    }

    return expired;
}

int pool_build_pollfds(struct ConnectionPool *pool,
                       struct pollfd *pollfds,
                       int capacity)
{
    if (pool == NULL || pollfds == NULL || capacity < 1 || pool->conns == NULL)
    {
        return 0;
    }

    int n = 0;

    for (size_t i = 0; i < pool->capacity && n < capacity; i++)
    {
        if (pool->conns[i].fd < 0)
        {
            continue;
        }

        short events = POLLIN;

        if (pool->conns[i].send_offset < pool->conns[i].send_length ||
            (!pool->conns[i].closing_after_flush &&
             pool->conns[i].expected != 0 &&
             pool->conns[i].received >= pool->conns[i].expected))
        {
            events |= POLLOUT;
        }

        pollfds[n].fd = pool->conns[i].fd;
        pollfds[n].events = events;
        pollfds[n].revents = 0;
        n++;
    }

    return n;
}