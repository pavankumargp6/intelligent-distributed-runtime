#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include "event_dispatch.h"
#include <netinet/in.h>
#include <arpa/inet.h>

#include "worker_connection.h"
#include "workload_routing.h"
#include "network_protocol.h"
#include "auth.h"
#include "auth_config.h"
#include "worker.h"
#include "worker_registration.h"
#include "wire_fields.h"
#include "log.h"

/* Legacy polling control traffic must recover from stale TCP sessions and
 * an unreachable replacement endpoint, just as event dispatch already
 * bounds its I/O. Keep the existing event I/O value separate. */
#define IDR_POLL_IO_SECONDS 4

static int connect_to_runtime(const char *host, int port, int event_dispatch)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
    {
        return -1;
    }

    /* Set timeouts before connect: on Linux SO_SNDTIMEO also bounds
     * blocking connect(). A timed-out connect is discarded, never reused.
     * SO_RCVTIMEO/SO_SNDTIMEO bound stalled send/receive syscalls, not
     * the total elapsed time of a deliberately slowly fragmented frame. */
    struct timeval tv = {
        .tv_sec = event_dispatch ? IDR_EVENT_IO_SECONDS : IDR_POLL_IO_SECONDS
    };
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) < 0)
    {
        close(fd);
        return -1;
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);

    if (inet_pton(AF_INET, host, &addr.sin_addr) <= 0)
    {
        close(fd);
        return -1;
    }

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        close(fd);
        return -1;
    }

    return fd;
}

int worker_connect(struct WorkerConnection *conn,
                   const char *host,
                   int port,
                   int worker_id)
{
    if (conn == NULL || host == NULL || port <= 0)
    {
        return 0;
    }

    /* Reuse existing connection if already connected */
    if (conn->connected && conn->fd >= 0)
    {
        return 1;
    }

    /*
     * Callers may pass conn->host back in (see the reconnect path in
     * worker_request_response), so save the arguments before the
     * reset clears the struct.
     */
    const char *saved_host = host;
    int saved_port = port;
    int saved_worker_id = worker_id;
    int saved_event = conn->event_dispatch;

    memset(conn, 0, sizeof(*conn));
    conn->fd = -1;
    conn->host = saved_host;
    conn->port = saved_port;
    conn->worker_id = saved_worker_id;
    conn->event_dispatch = saved_event;

    int fd = connect_to_runtime(host, port, conn->event_dispatch);
    if (fd < 0)
    {
        return 0;
    }

    conn->fd = fd;
    conn->connected = 1;
    return 1;
}

void worker_disconnect(struct WorkerConnection *conn)
{
    if (conn == NULL)
    {
        return;
    }

    if (conn->fd >= 0)
    {
        close(conn->fd);
        conn->fd = -1;
    }
    conn->connected = 0;
}

int worker_is_connected(struct WorkerConnection *conn)
{
    if (conn == NULL)
    {
        return 0;
    }
    return conn->connected && conn->fd >= 0;
}

static int sign_message(const struct Worker *worker,
                        const char *plain,
                        char *signed_buf,
                        size_t signed_buf_size,
                        const char **out_message)
{
    if (!auth_config_is_secure())
    {
        *out_message = plain;
        return 1;
    }

    AuthResult r = auth_sign(auth_config_worker_secret(worker->id),
                             AUTH_DIR_WORKER_TO_COORD,
                             AUTH_ROLE_WORKER,
                             plain,
                             signed_buf,
                             signed_buf_size);

    if (r != AUTH_OK)
    {
        log_warn("worker_sign_failed", "auth_sign: %s", auth_result_name(r));
        return 0;
    }

    *out_message = signed_buf;
    return 1;
}

static int verify_response(const struct Worker *worker,
                           const char *signed_message,
                           char *verified_buffer,
                           size_t verified_buffer_size,
                           const char **out_message)
{
    if (!auth_config_is_secure())
    {
        *out_message = signed_message;
        return 1;
    }

    AuthResult r = auth_verify(auth_config_worker_secret(worker->id),
                               AUTH_DIR_COORD_TO_WORKER,
                               AUTH_ROLE_COORDINATOR,
                               signed_message,
                               verified_buffer,
                               verified_buffer_size);

    if (r != AUTH_OK)
    {
        log_warn("worker_verify_failed", "auth_verify: %s", auth_result_name(r));
        return 0;
    }

    *out_message = verified_buffer;
    return 1;
}

int worker_request_response(struct WorkerConnection *conn,
                            const struct Worker *worker,
                            const char *message,
                            const char **verified_response)
{
    if (conn == NULL || worker == NULL || message == NULL || verified_response == NULL)
    {
        return 0;
    }

    if (!conn->connected || conn->fd < 0)
    {
        if (!worker_connect(conn, conn->host, conn->port, conn->worker_id))
        {
            return 0;
        }
    }

    char nonce[IDR_EVENT_NONCE_LEN+1]={0}, correlated[AUTH_MAX_SIGNED_SIZE];
    const char *to_send = NULL;
    if (conn->event_dispatch) {
        if (!auth_config_is_secure() || !idr_event_nonce(nonce) ||
            !idr_event_wrap(message,nonce,correlated,sizeof correlated)) return 0;
        message=correlated;
    }
    if (!sign_message(worker, message, conn->signed_buffer, sizeof(conn->signed_buffer), &to_send))
    {
        return 0;
    }

    if (!send_message(conn->fd, to_send))
    {
        worker_disconnect(conn);
        return 0;
    }

    if (!receive_message(conn->fd, conn->response_buffer, sizeof(conn->response_buffer)))
    {
        worker_disconnect(conn);
        return 0;
    }

    const char *verified = NULL;
    if (!verify_response(worker, conn->response_buffer, conn->verified_buffer, sizeof(conn->verified_buffer), &verified))
    {
        worker_disconnect(conn);
        return 0;
    }

    if (conn->event_dispatch) {
        char echoed[IDR_EVENT_NONCE_LEN+1];
        if (idr_event_strip(conn->verified_buffer,echoed)!=1 || strcmp(nonce,echoed)) {
            log_warn("event_response_mismatch","Missing or mismatched request nonce.");
            worker_disconnect(conn);
            return 0;
        }
    }
    *verified_response = verified;
    return 1;
}

int worker_register(struct WorkerConnection *conn,
                    const struct Worker *worker,
                    int max_running_tasks)
{
    char plain[WORKER_REGISTRATION_MESSAGE_SIZE];

    if (!build_worker_registration_with_load(worker, 0, max_running_tasks,
                                              plain, sizeof(plain)))
    {
        return 0;
    }

    const char *verified = NULL;
    if (!worker_request_response(conn, worker, plain, &verified))
    {
        return 0;
    }

    return strcmp(verified, idr_registration_ack(worker)) == 0;
}

int worker_heartbeat(struct WorkerConnection *conn,
                     const struct Worker *worker,
                     int running_tasks,
                     int max_running_tasks)
{
    if (conn == NULL)
    {
        return 0;
    }

    char plain[128];

    /*
     * Append a nonce so two heartbeats in the same second do not
     * carry identical message text and get flagged as replays.
     * The coordinator parses the leading three fields and ignores
     * the trailing one.
     */
    int n = snprintf(plain, sizeof(plain),
                     "HEARTBEAT|%d|%d|%d|%lu",
                     worker->id,
                     running_tasks,
                     max_running_tasks,
                     conn->sequence++);
    if (n <= 0 || (size_t)n >= sizeof(plain))
    {
        return 0;
    }

    const char *verified = NULL;
    if (!worker_request_response(conn, worker, plain, &verified))
    {
        return 0;
    }

    if (strcmp(verified, "HEARTBEAT_ACK") == 0)
    {
        return 1;
    }

    /*
     * The coordinator answered but does not know this worker
     * (for example it restarted and lost the registry). The
     * caller must register again.
     */
    if (strcmp(verified, "HEARTBEAT_REJECT") == 0)
    {
        return -1;
    }

    return 0;
}

static int parse_task_assign(const char *message, struct Task *task)
{
    if (message == NULL || task == NULL)
    {
        return 0;
    }

    const char *prefix = "TASK_ASSIGN|";
    size_t prefix_length = strlen(prefix);

    if (strncmp(message, prefix, prefix_length) != 0)
    {
        return 0;
    }

    const char *cursor = message + prefix_length;
    long task_id = 0;

    if (!wire_read_int(&cursor, &task_id))
    {
        return 0;
    }

    if (!wire_read_delimiter(&cursor))
    {
        return 0;
    }

    memset(task, 0, sizeof(*task));
    task->id = (int)task_id;
    task->assigned_worker_id = -1;

    if (!wire_read_field(&cursor, task->command, sizeof(task->command)))
    {
        return 0;
    }

    if (!wire_read_delimiter(&cursor))
    {
        return 0;
    }

    long argument_count = 0;
    if (!wire_read_int(&cursor, &argument_count))
    {
        return 0;
    }

    if (argument_count < 0 || argument_count > TASK_ARGUMENT_COUNT)
    {
        return 0;
    }

    for (int i = 0; i < (int)argument_count; i++)
    {
        if (!wire_read_delimiter(&cursor))
        {
            return 0;
        }

        if (!wire_read_field(&cursor, task->arguments[i], sizeof(task->arguments[i])))
        {
            return 0;
        }
    }

    task->argument_count = (int)argument_count;

    if (!wire_read_delimiter(&cursor))
    {
        return 0;
    }

    long timeout = 0;
    if (!wire_read_int(&cursor, &timeout))
    {
        return 0;
    }

    task->timeout_seconds = (timeout > 0) ? (int)timeout : 0;

    long epoch = 0;
    if (wire_read_delimiter(&cursor) && wire_read_int(&cursor, &epoch))
    {
        task->epoch = (int)epoch;
    }
    else
    {
        task->epoch = 0;
    }

    long priority = 0;
    if (wire_read_delimiter(&cursor) && wire_read_int(&cursor, &priority))
    {
        task->priority = (int)priority;
    }
    else
    {
        task->priority = 0;
    }

    /*
     * Phase 6: optional leader fencing token (see
     * worker_task_client.c). A stale leader's assignment is
     * dropped rather than executed.
     */
    long leader_id = 0;
    long leader_term = 0;

    if (wire_read_delimiter(&cursor) &&
        wire_read_int(&cursor, &leader_id) &&
        wire_read_delimiter(&cursor) &&
        wire_read_int(&cursor, &leader_term))
    {
        static long highest_leader_term = -1;

        if (leader_term < highest_leader_term)
        {
            return 0;
        }

        if (leader_term > highest_leader_term)
        {
            highest_leader_term = leader_term;
        }
    }

    return 1;
}

int worker_request_task(struct WorkerConnection *conn,
                        const struct Worker *worker,
                        struct Task *task,
                        int *has_task)
{
    if (has_task) *has_task = 0;

    if (conn == NULL)
    {
        return 0;
    }

    char plain[64];
    int n = snprintf(plain, sizeof(plain),
                     "%s|%d|%lu",
                     conn->event_dispatch&&!conn->event_immediate?"TASK_WAIT":"TASK_REQUEST", worker->id,
                     conn->sequence++);
    if (n <= 0 || (size_t)n >= sizeof(plain))
    {
        return 0;
    }

    const char *verified = NULL;
    if (!worker_request_response(conn, worker, plain, &verified))
    {
        return 0;
    }

    if (strcmp(verified, "NO_TASK") == 0)
    {
        return 1;
    }

    if (parse_task_assign(verified, task))
    {
        if (has_task) *has_task = 1;
        return 1;
    }

    return 0;
}

int worker_accept_task(struct WorkerConnection *conn,
                       const struct Worker *worker,
                       int task_id,
                       int epoch)
{
    char plain[64];
    int n = snprintf(plain, sizeof(plain), "TASK_ACCEPT|%d|%d", task_id, epoch);
    if (n <= 0 || (size_t)n >= sizeof(plain))
    {
        return 0;
    }

    const char *verified = NULL;
    if (!worker_request_response(conn, worker, plain, &verified))
    {
        return 0;
    }

    if (conn->event_dispatch) {
        char expected[64];
        snprintf(expected,sizeof expected,"TASK_ACCEPT_ACK|%d",task_id);
        return strcmp(verified,expected)==0;
    }
    return strncmp(verified, "TASK_ACCEPT_ACK|", 16) == 0;
}

int worker_send_result(struct WorkerConnection *conn,
                       const struct Worker *worker,
                       const struct Task *task)
{
    char plain[256];
    int n = snprintf(plain, sizeof(plain),
                     "TASK_RESULT|%d|%d|%d|%d|%d",
                     task->id,
                     worker->id,
                     task->exit_status,
                     (int)task->state,
                     task->epoch);
    if (n <= 0 || (size_t)n >= sizeof(plain))
    {
        return 0;
    }

    const char *verified = NULL;
    if (!worker_request_response(conn, worker, plain, &verified))
    {
        return 0;
    }

    return strcmp(verified, "TASK_RESULT_ACK") == 0;
}