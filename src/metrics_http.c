#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "metrics_http.h"
#include "metrics_json.h"
#include "log.h"

static void set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);

    if (flags >= 0)
    {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

static void close_conn(struct MetricsHttpConn *conn)
{
    if (conn->fd >= 0)
    {
        close(conn->fd);
    }

    conn->fd = -1;
    conn->in_use = 0;
    conn->request_len = 0;
    conn->response_len = 0;
    conn->response_offset = 0;
}

int metrics_http_init(struct MetricsHttpServer *server, int port)
{
    if (server == NULL)
    {
        return 0;
    }

    memset(server, 0, sizeof(*server));
    server->listen_fd = -1;
    server->port = port;

    for (int i = 0; i < METRICS_HTTP_MAX_CONNS; i++)
    {
        server->conns[i].fd = -1;
    }

    if (port <= 0)
    {
        return 1;
    }

    const char *bind_addr = getenv("IDR_METRICS_BIND");

    if (bind_addr == NULL || bind_addr[0] == '\0')
    {
        bind_addr = "127.0.0.1";
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0)
    {
        log_error("metrics_socket_failed", "socket: %s", strerror(errno));
        return 0;
    }

    int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)port);

    if (inet_pton(AF_INET, bind_addr, &address.sin_addr) != 1)
    {
        log_error("metrics_bind_invalid",
                  "IDR_METRICS_BIND is not a valid IPv4 address: %s",
                  bind_addr);
        close(fd);
        return 0;
    }

    if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
        listen(fd, 8) < 0)
    {
        log_warn("metrics_listener_unavailable",
                 "Metrics listener on %s:%d unavailable: %s",
                 bind_addr, port, strerror(errno));
        close(fd);
        return 1;
    }

    set_nonblocking(fd);
    server->listen_fd = fd;

    log_info("metrics_listening",
             "Metrics endpoint on http://%s:%d/metrics "
             "(JSON: /api/metrics, health: /health, ready: /ready)",
             bind_addr, port);

    return 1;
}

void metrics_http_stop(struct MetricsHttpServer *server)
{
    if (server == NULL)
    {
        return;
    }

    if (server->listen_fd >= 0)
    {
        close(server->listen_fd);
        server->listen_fd = -1;
    }
}

void metrics_http_destroy(struct MetricsHttpServer *server)
{
    if (server == NULL)
    {
        return;
    }

    metrics_http_stop(server);

    for (int i = 0; i < METRICS_HTTP_MAX_CONNS; i++)
    {
        close_conn(&server->conns[i]);
    }
}

static void handle_accept(struct MetricsHttpServer *server)
{
    while (server->listen_fd >= 0)
    {
        int fd = accept(server->listen_fd, NULL, NULL);

        if (fd < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            /* EAGAIN or a transient failure: stop this round. */
            break;
        }

        set_nonblocking(fd);

        int slot = -1;

        for (int i = 0; i < METRICS_HTTP_MAX_CONNS; i++)
        {
            if (!server->conns[i].in_use)
            {
                slot = i;
                break;
            }
        }

        if (slot < 0)
        {
            close(fd);
            continue;
        }

        struct MetricsHttpConn *conn = &server->conns[slot];

        memset(conn, 0, sizeof(*conn));
        conn->fd = fd;
        conn->in_use = 1;
        conn->last_activity = time(NULL);
    }
}

/*
 * Parse "GET /path HTTP/1.1" and return the path without a query
 * string. Returns 1 on success, 0 when the request line is
 * malformed.
 */
static int parse_request_path(const char *request,
                              char *method,
                              size_t method_size,
                              char *path,
                              size_t path_size)
{
    const char *space = strchr(request, ' ');

    if (space == NULL || (size_t)(space - request) >= method_size)
    {
        return 0;
    }

    memcpy(method, request, (size_t)(space - request));
    method[space - request] = '\0';

    const char *path_start = space + 1;

    if (*path_start != '/')
    {
        return 0;
    }

    const char *path_end = path_start;

    while (*path_end != '\0' && *path_end != ' ' && *path_end != '?')
    {
        path_end++;
    }

    size_t length = (size_t)(path_end - path_start);

    if (length >= path_size)
    {
        return 0;
    }

    memcpy(path, path_start, length);
    path[length] = '\0';

    return 1;
}

static void build_response(struct MetricsHttpServer *server,
                           struct MetricsHttpConn *conn,
                           struct Runtime *runtime,
                           struct InFlightTable *table,
                           int draining,
                           int ready)
{
    char method[16];
    char path[256];

    if (conn->request_len == 0 ||
        !parse_request_path(conn->request, method, sizeof(method),
                            path, sizeof(path)))
    {
        build_bad_request_http_response(conn->response,
                                        sizeof(conn->response));
        conn->response_len = strlen(conn->response);
        return;
    }

    /*
     * Methods other than GET/HEAD are served the same read-only
     * body. Older probes used POST, and the endpoint has no
     * side effects, so rejecting them buys nothing.
     */

    int ok = 0;

    if (strcmp(path, "/api/metrics") == 0)
    {
        ok = build_metrics_http_response_ex(runtime, table, draining,
                                            conn->response,
                                            sizeof(conn->response));
    }
    else if (strcmp(path, "/metrics") == 0)
    {
        ok = build_prometheus_http_response(runtime, table, draining,
                                            conn->response,
                                            sizeof(conn->response));
    }
    else if (strcmp(path, "/health") == 0 ||
             strcmp(path, "/healthz") == 0)
    {
        ok = build_health_http_response(conn->response,
                                        sizeof(conn->response));
    }
    else if (strcmp(path, "/ready") == 0 ||
             strcmp(path, "/readyz") == 0)
    {
        ok = build_ready_http_response(ready, draining,
                                       conn->response,
                                       sizeof(conn->response));
    }
    else
    {
        build_not_found_http_response(conn->response,
                                      sizeof(conn->response));
        conn->response_len = strlen(conn->response);
        return;
    }

    if (!ok)
    {
        build_not_found_http_response(conn->response,
                                      sizeof(conn->response));
    }

    conn->response_len = strlen(conn->response);
    (void)server;
}

static int request_complete(const struct MetricsHttpConn *conn)
{
    if (conn->request_len >= 4)
    {
        for (size_t i = 3; i < conn->request_len; i++)
        {
            if (conn->request[i - 3] == '\r' &&
                conn->request[i - 2] == '\n' &&
                conn->request[i - 1] == '\r' &&
                conn->request[i] == '\n')
            {
                return 1;
            }
        }
    }

    return 0;
}

static void handle_read(struct MetricsHttpServer *server,
                        struct MetricsHttpConn *conn,
                        struct Runtime *runtime,
                        struct InFlightTable *table,
                        int draining,
                        int ready)
{
    while (1)
    {
        if (conn->request_len >= sizeof(conn->request) - 1)
        {
            build_bad_request_http_response(conn->response,
                                            sizeof(conn->response));
            conn->response_len = strlen(conn->response);
            return;
        }

        ssize_t received = recv(conn->fd,
                                conn->request + conn->request_len,
                                sizeof(conn->request) - 1 -
                                    conn->request_len,
                                0);

        if (received == 0)
        {
            close_conn(conn);
            return;
        }

        if (received < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                return;
            }
            close_conn(conn);
            return;
        }

        conn->request_len += (size_t)received;
        conn->request[conn->request_len] = '\0';
        conn->last_activity = time(NULL);

        if (request_complete(conn))
        {
            build_response(server, conn, runtime, table, draining, ready);
            return;
        }
    }
}

static void handle_write(struct MetricsHttpConn *conn)
{
    while (conn->response_offset < conn->response_len)
    {
        ssize_t sent = send(conn->fd,
                            conn->response + conn->response_offset,
                            conn->response_len - conn->response_offset,
                            MSG_NOSIGNAL);

        if (sent < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                return;
            }
            close_conn(conn);
            return;
        }

        conn->response_offset += (size_t)sent;
        conn->last_activity = time(NULL);
    }

    close_conn(conn);
}

int metrics_http_append_pollfds(struct MetricsHttpServer *server,
                                struct pollfd *fds,
                                int offset,
                                int max)
{
    if (server == NULL || fds == NULL)
    {
        return 0;
    }

    int count = 0;

    if (server->listen_fd >= 0 && offset + count < max)
    {
        fds[offset + count].fd = server->listen_fd;
        fds[offset + count].events = POLLIN;
        fds[offset + count].revents = 0;
        count++;
    }

    for (int i = 0; i < METRICS_HTTP_MAX_CONNS; i++)
    {
        if (!server->conns[i].in_use)
        {
            continue;
        }

        if (offset + count >= max)
        {
            break;
        }

        short events = POLLIN;

        if (server->conns[i].response_len > 0 &&
            server->conns[i].response_offset <
                server->conns[i].response_len)
        {
            events = POLLOUT;
        }

        fds[offset + count].fd = server->conns[i].fd;
        fds[offset + count].events = events;
        fds[offset + count].revents = 0;
        count++;
    }

    return count;
}

void metrics_http_handle_poll(struct MetricsHttpServer *server,
                              struct Runtime *runtime,
                              struct InFlightTable *table,
                              int draining,
                              int ready,
                              const struct pollfd *fds,
                              int offset,
                              int count)
{
    if (server == NULL || fds == NULL)
    {
        return;
    }

    int index = 0;

    if (server->listen_fd >= 0)
    {
        if (index >= count)
        {
            return;
        }

        if (fds[offset + index].revents & POLLIN)
        {
            handle_accept(server);
        }

        index++;
    }

    for (int i = 0; i < METRICS_HTTP_MAX_CONNS && index < count; i++)
    {
        struct MetricsHttpConn *conn = &server->conns[i];

        if (!conn->in_use)
        {
            continue;
        }

        short revents = fds[offset + index].revents;
        index++;

        if (!(revents & (POLLIN | POLLOUT | POLLHUP | POLLERR)))
        {
            continue;
        }

        if (revents & (POLLHUP | POLLERR))
        {
            close_conn(conn);
            continue;
        }

        if (revents & POLLOUT)
        {
            handle_write(conn);
            continue;
        }

        if (revents & POLLIN)
        {
            handle_read(server, conn, runtime, table, draining, ready);
        }
    }
}

void metrics_http_expire(struct MetricsHttpServer *server, time_t now)
{
    if (server == NULL)
    {
        return;
    }

    for (int i = 0; i < METRICS_HTTP_MAX_CONNS; i++)
    {
        struct MetricsHttpConn *conn = &server->conns[i];

        if (conn->in_use &&
            now - conn->last_activity >
                METRICS_HTTP_IDLE_TIMEOUT_SECONDS)
        {
            close_conn(conn);
        }
    }
}
