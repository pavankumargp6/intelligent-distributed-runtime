#ifndef METRICS_HTTP_H
#define METRICS_HTTP_H

#include <poll.h>
#include <time.h>

struct Runtime;
struct InFlightTable;

#define METRICS_HTTP_MAX_CONNS 8
#define METRICS_HTTP_REQUEST_MAX 2048
#define METRICS_HTTP_RESPONSE_MAX 8192
#define METRICS_HTTP_IDLE_TIMEOUT_SECONDS 5

struct MetricsHttpConn
{
    int fd;
    int in_use;
    char request[METRICS_HTTP_REQUEST_MAX];
    size_t request_len;
    char response[METRICS_HTTP_RESPONSE_MAX];
    size_t response_len;
    size_t response_offset;
    time_t last_activity;
};

struct MetricsHttpServer
{
    int listen_fd;
    int port;
    struct MetricsHttpConn conns[METRICS_HTTP_MAX_CONNS];
};

/*
 * Open the metrics/HTTP listener. A port <= 0 disables the listener
 * (listen_fd stays -1 and the function succeeds). Bind errors are
 * logged and disable the listener without failing coordinator
 * startup.
 *
 * Returns 1 on success, 0 on allocation or socket setup failure.
 */
int metrics_http_init(struct MetricsHttpServer *server, int port);

/*
 * Close the listener and every accepted connection.
 */
void metrics_http_destroy(struct MetricsHttpServer *server);

/*
 * Close only the listener, keeping in-flight responses drainable.
 * Used by graceful shutdown to stop accepting new scrapes.
 */
void metrics_http_stop(struct MetricsHttpServer *server);

/*
 * Append the listener and every in-use connection to a pollfd
 * array. Returns the number of entries appended.
 */
int metrics_http_append_pollfds(struct MetricsHttpServer *server,
                                struct pollfd *fds,
                                int offset,
                                int max);

/*
 * Service one poll result slice. The slice layout must match what
 * metrics_http_append_pollfds produced.
 */
void metrics_http_handle_poll(struct MetricsHttpServer *server,
                              struct Runtime *runtime,
                              struct InFlightTable *table,
                              int draining,
                              int ready,
                              const struct pollfd *fds,
                              int offset,
                              int count);

/*
 * Close idle request connections.
 */
void metrics_http_expire(struct MetricsHttpServer *server, time_t now);

#endif
