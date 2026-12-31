#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <time.h>

#include <poll.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "runtime_server.h"
#include "workload_routing.h"
#include "wire_fields.h"
#include <limits.h>
#include "network_protocol.h"
#include "worker_registration.h"
#include "runtime_limits.h"
#include "coordinator_tasks.h"
#include "coordinator_handlers.h"
#include "connection_pool.h"
#include "recovery.h"
#include "wal.h"
#include "metrics_http.h"
#include "auth.h"
#include "auth_config.h"
#include "log.h"
#include "policy.h"
#include "ha.h"
#include "ha_config.h"

#if IDR_TLS_MBEDTLS
#include "tls.h"
#endif

#define DEFAULT_WAL_PATH "./idr-wal.log"
#define DEFAULT_BIND_ADDR "127.0.0.1"
#define DEFAULT_METRICS_PORT 8080
#define DEFAULT_DRAIN_TIMEOUT_SECONDS 30

static volatile sig_atomic_t g_shutdown_requested = 0;
static unsigned long g_connection_counter = 0;

static void shutdown_signal_handler(int signum)
{
    (void)signum;
    g_shutdown_requested = 1;
}

static int install_shutdown_handlers(void)
{
    struct sigaction action;

    memset(&action, 0, sizeof(action));
    action.sa_handler = shutdown_signal_handler;
    sigemptyset(&action.sa_mask);
    /*
     * No SA_RESTART: poll() should return EINTR so the loop can
     * notice g_shutdown_requested immediately.
     */
    action.sa_flags = 0;

    if (sigaction(SIGTERM, &action, NULL) != 0)
    {
        return 0;
    }

    if (sigaction(SIGINT, &action, NULL) != 0)
    {
        return 0;
    }

    return 1;
}

static int metrics_port_from_env(void)
{
    const char *value = getenv("IDR_METRICS_PORT");

    if (value == NULL || value[0] == '\0')
    {
        return DEFAULT_METRICS_PORT;
    }

    int parsed = atoi(value);

    if (parsed < 0 || parsed > 65535)
    {
        return DEFAULT_METRICS_PORT;
    }

    return parsed;
}

static int drain_timeout_from_env(void)
{
    const char *value = getenv("IDR_DRAIN_TIMEOUT_SECONDS");

    if (value == NULL || value[0] == '\0')
    {
        return DEFAULT_DRAIN_TIMEOUT_SECONDS;
    }

    int parsed = atoi(value);

    if (parsed < 0)
    {
        return 0;
    }

    if (parsed > 3600)
    {
        return 3600;
    }

    return parsed;
}

static int count_inflight_tasks(struct InFlightTable *table)
{
    int inflight = 0;

    for (size_t i = 0; i < table->capacity; i++)
    {
        if (table->entries[i].in_use)
        {
            inflight++;
        }
    }

    return inflight;
}

static void set_connection_correlation(struct Connection *conn)
{
    char correlation[32];

    snprintf(correlation, sizeof(correlation), "c-%06lx",
             conn->corr_id);
    log_set_correlation(correlation);
}

#if IDR_TLS_MBEDTLS
static struct TlsConfig *tls_config = NULL;
#endif

static int is_loopback_address(const char *addr)
{
    if (addr == NULL)
    {
        return 0;
    }

    return strcmp(addr, "127.0.0.1") == 0 ||
           strcmp(addr, "::1") == 0 ||
           strcmp(addr, "localhost") == 0;
}

/* Bare admin commands can arrive as KEYWORD|timestamp|MAC in secure
 * mode. Classify only the exact keyword boundary before verification.
 * Dispatch still requires an exact unsigned command after verification. */
static int admin_keyword(const char *message, const char *keyword)
{
    size_t n = strlen(keyword);
    return strncmp(message, keyword, n) == 0 &&
           (message[n] == '\0' || message[n] == '|');
}

/*
 * Classify a wire message by its first keyword. Sets expected_dir,
 * expected_role and is_worker_message on success. Returns 1 on
 * a recognized message, 0 on unknown.
 *
 * A message that does not begin with a known keyword is
 * rejected. This is where the coordinator decides which role
 * the sender claims to be, and thus which secret is required
 * to authenticate them.
 */
static int classify_message(const char *message,
                            AuthDirection *expected_dir,
                            AuthRole *expected_role,
                            int *is_worker_message)
{
    if (message == NULL)
    {
        return 0;
    }

    if (strncmp(message, "REGISTER|", 9) == 0 ||
        strncmp(message, "HEARTBEAT|", 10) == 0 ||
        strncmp(message, "TASK_REQUEST|", 13) == 0 ||
        strncmp(message, "TASK_WAIT|", 10) == 0 ||
        strncmp(message, "TASK_ACCEPT|", 12) == 0 ||
        strncmp(message, "TASK_RESULT|", 12) == 0)
    {
        *expected_dir = AUTH_DIR_WORKER_TO_COORD;
        *expected_role = AUTH_ROLE_WORKER;
        *is_worker_message = 1;
        return 1;
    }
    if (strncmp(message, "SUBMIT|", 7) == 0 ||
        strncmp(message, "QUERY|", 6) == 0 ||
        admin_keyword(message, "METRICS") ||
        admin_keyword(message, "WORKERS") ||
        admin_keyword(message, "TASKS") ||
        admin_keyword(message, "DRAIN") ||
        admin_keyword(message, "RESUME") ||
        admin_keyword(message, "SNAPSHOT") ||
        admin_keyword(message, "HA_STATUS") ||
        admin_keyword(message, "STATUS"))

    {
        *expected_dir = AUTH_DIR_CLIENT_TO_COORD;
        *expected_role = AUTH_ROLE_CLIENT;
        *is_worker_message = 0;
        return 1;
    }

    return 0;
}

static struct WorkerRegistryEntry *event_entry(struct Runtime *runtime,int worker_id)
{
    for (int i=0;i<runtime->registry.count;i++)
        if (runtime->registry.workers[i].worker.id==worker_id) return &runtime->registry.workers[i];
    return NULL;
}

/* A wait owns no task or memory reservation. Only the normal dispatch
 * handler may grant a lease, and only after rechecking current state. */
static int park_event_wait(struct Runtime *runtime,struct ConnectionPool *pool,
                           struct Connection *conn,const char *msg)
{
    const char *cursor=msg+10;
    long id,seq;
    if (!conn->response_nonce[0] || runtime->ha ||
        !wire_read_int(&cursor,&id) || id<=0 || id>INT_MAX ||
        !wire_read_delimiter(&cursor) || !wire_read_int(&cursor,&seq) ||
        seq<0 || *cursor!='\0') {
        pool_send_message(conn,"EVENT_REJECT");
        return 0;
    }
    struct WorkerRegistryEntry *e=event_entry(runtime,(int)id);
    uint64_t now=idr_event_now_ms();
    if (!e || !(e->worker.cpu_workload_path[0] ||
               (e->worker.gpu_memory_budget_bytes && e->worker.cuda_workload_path[0])) ||
        !is_worker_live(&runtime->registry,(int)id) || e->running_tasks!=0 || !now) {
        pool_send_message(conn,"EVENT_REJECT");
        return 0;
    }
    for (size_t i=0;i<pool->capacity;i++) {
        struct Connection *other=&pool->conns[i];
        if (other!=conn && other->fd>=0 && other->wait_worker_id==id &&
            other->wait_generation==e->registration_generation) {
            pool_send_message(conn,"EVENT_REJECT");
            return 0;
        }
    }
    conn->wait_worker_id=(int)id;
    conn->wait_generation=e->registration_generation;
    conn->wait_deadline_ms=now+IDR_EVENT_WAIT_MS;
    log_debug("event_wait_parked","worker=%ld",id);
    return 1;
}

/* Run after all ready sockets have been handled, before group commit.
 * SUBMIT and RESULT/accept changes can wake a waiter during that same
 * iteration. The poll timeout is merely a bounded idle/maintenance tick. */
static void service_event_waiters(struct Runtime *runtime,struct InFlightTable *table,
                                  struct ConnectionPool *pool)
{
    uint64_t now=idr_event_now_ms();
    for (size_t i=0;i<pool->capacity;i++) {
        struct Connection *c=&pool->conns[i];
        if (c->fd<0 || !c->wait_worker_id) continue;
        struct WorkerRegistryEntry *e=event_entry(runtime,c->wait_worker_id);
        int worker_id=c->wait_worker_id;
        int answered=0;
        set_connection_correlation(c);
        if (!e || e->registration_generation!=c->wait_generation ||
            !is_worker_live(&runtime->registry,worker_id) || !now || runtime->ha) {
            answered=1;
            pool_queue_message(c,"EVENT_REJECT");
        } else if (now>=c->wait_deadline_ms) {
            answered=1;
            pool_queue_message(c,"NO_TASK");
        } else if (runtime->task_manager->queue.count>0) {
            char request[64];
            snprintf(request,sizeof request,"TASK_REQUEST|%d",worker_id);
            int rc=coordinator_try_task_request(runtime,table,c,request,1);
            if (rc!=2) {
                answered=1;
                if (rc==1) log_debug("event_wait_dispatch","worker=%d",worker_id);
            }
        }
        if (answered) {
            c->wait_worker_id=0;
            c->wait_deadline_ms=0;
            c->wait_generation=0;
            c->last_activity=time(NULL);
            /* If dispatch was recorded but response construction failed, the
             * existing unaccepted-task deadline handles that lease. */
            if (c->send_offset==c->send_length) pool_remove(pool,(int)i);
        }
        log_set_correlation(NULL);
    }
}

static int handle_worker_message(
    struct Runtime *runtime,
    struct InFlightTable *table,
    struct ConnectionPool *pool,
    struct Connection *conn,
    const char *message)
{
    conn->response_nonce[0]='\0';
    AuthDirection expected_dir = AUTH_DIR_WORKER_TO_COORD;
    AuthRole expected_role = AUTH_ROLE_WORKER;
    int is_worker_message = 0;

    if (!classify_message(message,
                          &expected_dir,
                          &expected_role,
                          &is_worker_message))
    {
        log_warn("message_unknown",
                 "Unknown or unrecognized message: %.64s",
                 message);
        return 0;
    }

    /*
     * Verify the MAC in secure mode. In insecure mode we trust
     * the message as-is and use it directly for dispatch.
     *
     * For worker messages, we first try verification with the
     * shared worker secret for backward compatibility. Then we
     * update the response secret based on the worker identity
     * that will be extracted from the message.
     */
    char unsigned_buf[AUTH_MAX_SIGNED_SIZE];
    const char *dispatch_msg = message;
    int worker_id_for_secret = 0; /* 0 = use shared/fallback */

    if (auth_config_is_secure())
    {
        const char *secret = is_worker_message
            ? auth_config_worker_secret(0)  /* shared secret as fallback */
            : auth_config_client_secret();

        /* Build identity string for replay cache sharding */
        char identity[64];
        if (is_worker_message)
        {
            /* Will be updated after extracting worker_id */
            snprintf(identity, sizeof(identity), "worker:0");
        }
        else
        {
            snprintf(identity, sizeof(identity), "client:default");
        }

        AuthResult r = auth_verify_identity(secret,
                                           expected_dir,
                                           expected_role,
                                           message,
                                           identity,
                                           unsigned_buf,
                                           sizeof(unsigned_buf));

        if (r != AUTH_OK)
        {
            log_warn("auth_failed",
                     "Verification failed (%s) for message type %.32s",
                     auth_result_name(r),
                     message);
            return 0;
        }

        /* The full suffix was authenticated before stripping. Legacy
         * handlers see their original request grammar unchanged. */
        if (is_worker_message && idr_event_strip(unsigned_buf,conn->response_nonce)<0)
            return 0;
        dispatch_msg = unsigned_buf;
    }

    /*
     * Extract identity for replay cache and per-identity secrets.
     */
    char identity[64 + sizeof("client:") - 1];
    if (is_worker_message)
    {
        /* Extract worker_id from the message type */
        if (strncmp(dispatch_msg, "REGISTER|", 9) == 0)
        {
            int parsed_id;
            if (sscanf(dispatch_msg, "REGISTER|%d", &parsed_id) == 1)
            {
                worker_id_for_secret = parsed_id;
            }
        }
        else if (strncmp(dispatch_msg, "HEARTBEAT|", 10) == 0)
        {
            int parsed_id;
            if (sscanf(dispatch_msg, "HEARTBEAT|%d", &parsed_id) == 1)
            {
                worker_id_for_secret = parsed_id;
            }
        }
        else if (strncmp(dispatch_msg, "TASK_REQUEST|", 13) == 0)
        {
            int parsed_id;
            if (sscanf(dispatch_msg, "TASK_REQUEST|%d", &parsed_id) == 1)
            {
                worker_id_for_secret = parsed_id;
            }
        }
        else if (strncmp(dispatch_msg, "TASK_ACCEPT|", 12) == 0)
        {
            int parsed_id, epoch;
            if (sscanf(dispatch_msg, "TASK_ACCEPT|%d|%d", &parsed_id, &epoch) == 2)
            {
                worker_id_for_secret = parsed_id;
            }
        }
        else if (strncmp(dispatch_msg, "TASK_RESULT|", 12) == 0)
        {
            int parsed_id;
            if (sscanf(dispatch_msg, "TASK_RESULT|%d", &parsed_id) == 1)
            {
                worker_id_for_secret = parsed_id;
            }
        }

        snprintf(identity, sizeof(identity), "worker:%d", worker_id_for_secret);
    }
    else
    {
        /* For client messages, extract client_id from SUBMIT or QUERY */
        char client_id[64] = "default";
        if (strncmp(dispatch_msg, "SUBMIT|", 7) == 0)
        {
            /* SUBMIT|client_id|... */
            const char *p = dispatch_msg + 7;
            const char *pipe = strchr(p, '|');
            if (pipe)
            {
                size_t len = pipe - p;
                if (len < sizeof(client_id))
                {
                    memcpy(client_id, p, len);
                    client_id[len] = '\0';
                }
            }
        }
        else if (strncmp(dispatch_msg, "QUERY|", 6) == 0)
        {
            /* QUERY|task_id|... or QUERY|client_id|... depending on format */
            /* For now use "default" unless we have a better format */
        }
        else if (strcmp(dispatch_msg, "STATUS") == 0 ||
                 strcmp(dispatch_msg, "METRICS") == 0)
        {
            /* No client_id in these messages */
        }

        snprintf(identity, sizeof(identity), "client:%s", client_id);
    }

    /*
     * Re-verify with the correct identity for replay cache sharding
     * (only needed if we need different shard). The first verification
     * used a generic identity, which may put the MAC in wrong shard.
     * For proper isolation, we should use the identity from the start.
     * 
     * Actually, the first auth_verify_identity already added the MAC to
     * the cache. We should use the right identity from the start.
     * But we need the identity from the message which we extract after
     * verification. This is a chicken-and-egg problem.
     * 
     * Solution: For workers, we can use the fallback identity "worker:0"
     * since workers need to authenticate first before we know their ID.
     * For clients, we can extract client_id before verification if the
     * message format supports it.
     * 
     * Let's update: for clients, extract client_id before verification.
     * For workers, use "worker:0" as a shared shard for authentication,
     * then verify again with the actual worker_id for subsequent messages.
     * 
     * Actually, the replay cache is per-shard. The first message from a
     * new worker will go to shard 0, then subsequent messages will go
     * to the correct shard. This is acceptable since the first message
     * is REGISTER which establishes the identity.
     */

    /*
     * For worker messages, extract the worker_id early so we can
     * use the correct per-worker secret for signing responses.
     */
    if (is_worker_message)
    {
        /* Extract worker_id from the message type */
        if (strncmp(dispatch_msg, "REGISTER|", 9) == 0)
        {
            int parsed_id;
            if (sscanf(dispatch_msg, "REGISTER|%d", &parsed_id) == 1)
            {
                worker_id_for_secret = parsed_id;
            }
        }
        else if (strncmp(dispatch_msg, "HEARTBEAT|", 10) == 0)
        {
            int parsed_id;
            if (sscanf(dispatch_msg, "HEARTBEAT|%d", &parsed_id) == 1)
            {
                worker_id_for_secret = parsed_id;
            }
        }
        else if (strncmp(dispatch_msg, "TASK_REQUEST|", 13) == 0)
        {
            int parsed_id;
            if (sscanf(dispatch_msg, "TASK_REQUEST|%d", &parsed_id) == 1)
            {
                worker_id_for_secret = parsed_id;
            }
        }
        else if (strncmp(dispatch_msg, "TASK_ACCEPT|", 12) == 0)
        {
            int parsed_id, epoch;
            if (sscanf(dispatch_msg, "TASK_ACCEPT|%d|%d", &parsed_id, &epoch) == 2)
            {
                worker_id_for_secret = parsed_id;
            }
        }
        else if (strncmp(dispatch_msg, "TASK_RESULT|", 12) == 0)
        {
            int parsed_id;
            if (sscanf(dispatch_msg, "TASK_RESULT|%d", &parsed_id) == 1)
            {
                worker_id_for_secret = parsed_id;
            }
        }

        /*
         * Record the authenticated role on the connection, and the
         * secret to use for signing the response. We use the
         * per-worker secret if configured, falling back to shared.
         */
        conn->peer_role = CONN_ROLE_WORKER;
        conn->response_direction = AUTH_DIR_COORD_TO_WORKER;
        conn->response_secret = auth_config_is_secure()
            ? auth_config_worker_secret(conn->response_nonce[0]?0:worker_id_for_secret)
            : NULL;
    }
    else
    {
        conn->peer_role = CONN_ROLE_CLIENT;
        conn->response_direction = AUTH_DIR_COORD_TO_CLIENT;
        
        /* Extract client_id for per-client secret lookup */
        char client_id[64] = "default";
        if (strncmp(dispatch_msg, "SUBMIT|", 7) == 0)
        {
            /* SUBMIT|client_id|... */
            const char *p = dispatch_msg + 7;
            const char *pipe = strchr(p, '|');
            if (pipe)
            {
                size_t len = pipe - p;
                if (len < sizeof(client_id))
                {
                    memcpy(client_id, p, len);
                    client_id[len] = '\0';
                }
            }
        }
        
        conn->response_secret = auth_config_is_secure()
            ? auth_config_client_secret_by_id(client_id)
            : NULL;
    }

    log_debug("message_received",
              "Received: %s",
              dispatch_msg);

    if (strncmp(dispatch_msg, "REGISTER|", 9) == 0)
    {
        struct Worker worker = {0};
        int running_tasks = 0;
        int max_running_tasks = DEFAULT_WORKER_MAX_TASKS;

        if (!parse_worker_registration_with_load(dispatch_msg,
                                                 &worker,
                                                 &running_tasks,
                                                 &max_running_tasks))
        {
            /* Backward compatibility: try the old format without load fields. */
            if (!parse_worker_registration(dispatch_msg, &worker))
            {
                log_warn("registration_invalid",
                         "Invalid worker registration.");
                pool_send_message(conn, "REGISTER_REJECT");
                return 0;
            }
        }

        if (worker.cuda_stream_slots && (runtime->ha || !conn->response_nonce[0])) {
            pool_send_message(conn,"REGISTER_REJECT");
            return 0;
        }
        if (worker.cuda_stream_slots)
            log_info("cuda_stream_capability","worker=%d slots=%d arena_bytes=%llu",worker.id,
                     worker.cuda_stream_slots,(unsigned long long)worker.gpu_memory_budget_bytes);
        log_info("worker_registration",
                 "Worker registration: id=%d cpu=%.2f%% mem_mb=%ld running=%d max=%d",
                 worker.id,
                 worker.resources.total_cpu_percent,
                 worker.resources.total_memory_mb,
                 running_tasks,
                 max_running_tasks);
        if (worker.gpu_memory_budget_bytes)
            log_info("gpu_memory_capability","worker=%d budget_bytes=%llu",worker.id,
                     (unsigned long long)worker.gpu_memory_budget_bytes);
        else if (worker.cuda_workload_path[0])
            log_info("worker_cuda_capability", "Worker %d registered CUDA_V1, one dedicated slot.", worker.id);
        if (worker.cpu_workload_path[0])
            log_info("worker_cpu_capability", "Worker %d registered CPU_V1, one dedicated slot.", worker.id);
        /* Milestone H.2: If this worker was already registered,
         * it means the old instance is gone (crashed or restarted).
         * Any tasks it was running are lost and must be failed
         * immediately.
         *
         * Note: this runs even if the old entry is still ACTIVE,
         * because a re-registration is definitive proof the old
         * process is gone. The heartbeat timeout (10s) handles
         * workers that disappear without re-registering. */
        int existing_index = -1;
        for (int i = 0; i < runtime->registry.count; i++) {
            if (runtime->registry.workers[i].worker.id == worker.id) {
                existing_index = i;
                break;
            }
        }
        if (existing_index >= 0)
        {
            int reaped = coordinator_reap_worker_tasks(runtime, table, worker.id);
            if (reaped > 0)
            {
                log_warn("worker_reincarnated",
                         "Worker %d re-registered; failed %d orphaned tasks.",
                         worker.id, reaped);
            }
        }



        if (!runtime_register_worker(runtime, &worker))
        {
            log_warn("registration_failed",
                     "Failed to register worker.");
            pool_send_message(conn, "REGISTER_REJECT");
            return 0;
        }

        /*
         * Update the coordinator's admission-control view of this
         * worker with the running count and capacity reported by
         * the worker at registration time.
         */
        worker_update_load(&runtime->registry,
                           worker.id,
                           running_tasks,
                           max_running_tasks);

        log_info("worker_registered",
                 "Worker registered with runtime. ✅");

        if (!pool_send_message(conn, idr_registration_ack(&worker)))
        {
            log_warn("register_ack_failed",
                     "Failed to queue registration acknowledgement.");
            return 0;
        }

        log_debug("register_ack_sent", "Sent: REGISTER_ACK");
        return 1;
    }

    if (strncmp(dispatch_msg, "HEARTBEAT|", 10) == 0)
    {
        int worker_id;
        int running_tasks;
        int max_running_tasks;

        if (!parse_worker_heartbeat_with_load(dispatch_msg,
                                              &worker_id,
                                              &running_tasks,
                                              &max_running_tasks))
        {
            /* Backward compatibility: try the old format without load fields. */
            if (!parse_worker_heartbeat(dispatch_msg, &worker_id))
            {
                log_warn("heartbeat_invalid",
                         "Invalid heartbeat message.");
                pool_send_message(conn, "HEARTBEAT_REJECT");
                return 0;
            }
            /* Old format: assume running=0, max=default. */
            running_tasks = 0;
            max_running_tasks = DEFAULT_WORKER_MAX_TASKS;
        }

        log_debug("heartbeat_received",
                  "Heartbeat received from worker %d.",
                  worker_id);

        if (!worker_update_load(&runtime->registry,
                                worker_id,
                                running_tasks,
                                max_running_tasks))
        {
            log_warn("heartbeat_unknown_worker",
                     "Unknown worker: %d",
                     worker_id);
            pool_send_message(conn, "HEARTBEAT_REJECT");
            return 0;
        }

        if (!pool_send_message(conn, "HEARTBEAT_ACK"))
        {
            log_warn("heartbeat_ack_failed",
                     "Failed to queue heartbeat acknowledgement.");
            return 0;
        }

        log_debug("heartbeat_ack_sent", "Sent: HEARTBEAT_ACK");
        return 1;
    }

    if (strncmp(dispatch_msg, "SUBMIT|", 7) == 0)
    {
        return coordinator_handle_submit(
            runtime, table, conn, dispatch_msg);
    }

    if (strncmp(dispatch_msg,"TASK_WAIT|",10)==0)
        return park_event_wait(runtime,pool,conn,dispatch_msg);

    if (strncmp(dispatch_msg, "TASK_REQUEST|", 13) == 0)
    {
        return coordinator_handle_task_request(
            runtime, table, conn, dispatch_msg);
    }

    if (strncmp(dispatch_msg, "TASK_ACCEPT|", 12) == 0)
    {
        return coordinator_handle_task_accept(
            runtime, table, conn, dispatch_msg);
    }

    if (strncmp(dispatch_msg, "TASK_RESULT|", 12) == 0)
    {
        return coordinator_handle_task_result(
            runtime, table, conn, dispatch_msg);
    }

    if (strncmp(dispatch_msg, "QUERY|", 6) == 0)
    {
        return coordinator_handle_query(
            runtime, table, conn, dispatch_msg);
    }

    if (strcmp(dispatch_msg, "STATUS") == 0)
    {
        return coordinator_handle_status(
            runtime, table, conn);
    }
    if (strcmp(dispatch_msg, "METRICS") == 0)
    {
        return coordinator_handle_metrics(
            runtime, table, conn);
    }

    if (strcmp(dispatch_msg, "WORKERS") == 0)
    {
        return coordinator_handle_workers(runtime, conn);
    }

    if (strcmp(dispatch_msg, "TASKS") == 0)
    {
        return coordinator_handle_tasks(runtime, table, conn);
    }

    if (strcmp(dispatch_msg, "DRAIN") == 0)
    {
        return coordinator_handle_drain(runtime, conn, 1);
    }

    if (strcmp(dispatch_msg, "RESUME") == 0)
    {
        return coordinator_handle_drain(runtime, conn, 0);
    }

    if (strcmp(dispatch_msg, "SNAPSHOT") == 0)
    {
        return coordinator_handle_snapshot(runtime, table, conn);
    }

    if (strcmp(dispatch_msg, "HA_STATUS") == 0)
    {
        return coordinator_handle_ha_status(runtime, conn);
    }

    log_warn("message_unknown",
             "Unknown message after auth: %.64s",
             dispatch_msg);
    return 0;
}

int start_runtime_server(
    struct Runtime *runtime,
    int port)
{
    if (runtime == NULL)
    {
        return 0;
    }

    if (!install_shutdown_handlers())
    {
        log_warn("signal_handlers_failed",
                 "Could not install SIGTERM/SIGINT handlers: %s",
                 strerror(errno));
    }

    /*
     * Read the authentication configuration before doing
     * anything else. Refuse to start if the configuration is
     * invalid.
     */
    if (!auth_config_init())
    {
        log_error("auth_config_invalid",
                  "Authentication configuration is invalid. "
                  "Set IDR_WORKER_SECRET and IDR_CLIENT_SECRET to "
                  "at least %d bytes each, or set IDR_INSECURE=1 "
                  "for loopback-only development.",
                  AUTH_CONFIG_MIN_SECRET_BYTES);
        return 0;
    }

    /* Initialize policy engine */
    if (!policy_init())
    {
        log_error("policy_init_failed", "Failed to initialize policy engine");
        return 0;
    }

    struct InFlightTable in_flight;
    coordinator_tasks_init(&in_flight,
                           runtime_inflight_capacity(),
                           runtime_completed_capacity(),
                           runtime_result_retention_capacity(),
                           0);

    runtime->scheduler->inflight=&in_flight;

    const char *wal_path = getenv("IDR_WAL_PATH");
    if (wal_path == NULL || wal_path[0] == '\0')
    {
        wal_path = DEFAULT_WAL_PATH;
    }

    runtime->wal.fd = -1;

    /*
     * Load the newest valid snapshot, replay the WAL segments
     * after it, import a legacy single-file log once, apply the
     * recovery policy, and open the WAL for append.
     *
     * Failure here is fatal: starting with partial state would
     * silently lose accepted work.
     */
    if (!recovery_start(runtime, &in_flight, wal_path))
    {
        log_error("wal_recovery_failed",
                  "Could not recover durable state; refusing to start.");
        return 0;
    }

    /*
     * Recovery is complete and the WAL is appendable. Readiness
     * probes may now succeed once the listener is up.
     */
    runtime->ready = 1;

    log_info("wal_opened", "Write-ahead log: %s", wal_path);

    const char *bind_addr = getenv("IDR_BIND_ADDR");
    if (bind_addr == NULL || bind_addr[0] == '\0')
    {
        bind_addr = DEFAULT_BIND_ADDR;
    }

    /*
     * In insecure mode, require the bind address to be
     * loopback. This is a hard guarantee: insecure mode can
     * only ever accept local traffic.
     */
    if (!auth_config_is_secure())
    {
        if (!is_loopback_address(bind_addr))
        {
            log_error("auth_insecure_bind_refused",
                      "IDR_INSECURE=1 requires a loopback bind "
                      "address; got %s. Refusing to start.",
                      bind_addr);
            wal_close(&runtime->wal);
            return 0;
        }

        log_warn("auth_mode_insecure",
                 "Running without authentication. "
                 "Loopback-only. Do not use in production.");
    }
    else
    {
        log_info("auth_mode_secure",
                 "Authentication enabled. "
                 "Every message will be verified.");
    }

    struct ConnectionPool pool;
    size_t pool_capacity = runtime_connection_pool_capacity();
    if (!pool_init(&pool, pool_capacity))
    {
        log_error("connection_pool_init_failed",
                  "Failed to allocate connection pool");
        wal_close(&runtime->wal);
        return 0;
    }

    int server_socket = socket(AF_INET, SOCK_STREAM, 0);

    if (server_socket < 0)
    {
        perror("socket");
        wal_close(&runtime->wal);
        pool_destroy(&pool);
        return 0;
    }

    int reuse = 1;

    if (setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR,
                   &reuse, sizeof(reuse)) < 0)
    {
        perror("setsockopt");
        close(server_socket);
        wal_close(&runtime->wal);
        pool_destroy(&pool);
        return 0;
    }

    int flags = fcntl(server_socket, F_GETFL, 0);

    if (flags < 0 ||
        fcntl(server_socket, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        perror("fcntl");
        close(server_socket);
        wal_close(&runtime->wal);
        pool_destroy(&pool);
        return 0;
    }

    struct sockaddr_in server_address = {0};

    server_address.sin_family = AF_INET;
    server_address.sin_port = htons(port);

    if (inet_pton(AF_INET, bind_addr,
                  &server_address.sin_addr) != 1)
    {
        log_error("bind_addr_invalid",
                  "IDR_BIND_ADDR is not a valid IPv4 address: %s",
                  bind_addr);
        close(server_socket);
        wal_close(&runtime->wal);
        pool_destroy(&pool);
        return 0;
    }

    if (bind(server_socket,
             (struct sockaddr *)&server_address,
             sizeof(server_address)) < 0)
    {
        perror("bind");
        close(server_socket);
        wal_close(&runtime->wal);
        pool_destroy(&pool);
        return 0;
    }

    if (listen(server_socket, 16) < 0)
    {
        perror("listen");
        close(server_socket);
        wal_close(&runtime->wal);
        pool_destroy(&pool);
        return 0;
    }

    printf("\n");
    printf("========================================\n");
    printf("        RUNTIME TCP COORDINATOR\n");
    printf("========================================\n");
    printf("Bind   : %s\n", bind_addr);
    printf("Port   : %d\n", port);
    printf("Auth   : %s\n",
           auth_config_is_secure() ? "secure" : "insecure (loopback only)");
#if IDR_TLS_MBEDTLS
    printf("TLS    : %s\n", tls_config != NULL ? "enabled (TLS 1.3)" : "disabled");
#endif
    printf("Status : LISTENING\n");
    printf("========================================\n");

#if IDR_TLS_MBEDTLS
    if (getenv("IDR_TLS_CERT_FILE") != NULL ||
        getenv("IDR_TLS_REQUIRE_CLIENT_CERT") != NULL)
    {
        const char *cert_file = getenv("IDR_TLS_CERT_FILE");
        const char *key_file = getenv("IDR_TLS_KEY_FILE");
        const char *ca_file = getenv("IDR_TLS_CA_FILE");
        int require_client_cert = getenv("IDR_TLS_REQUIRE_CLIENT_CERT") != NULL ? 1 : 0;

        tls_config = tls_config_new_server(cert_file, key_file, ca_file);
        if (tls_config == NULL)
        {
            log_error("tls_init", "Failed to initialize TLS configuration");
            wal_close(&runtime->wal);
            pool_destroy(&pool);
            return 0;
        }
        tls_config->require_client_cert = require_client_cert;

        log_info("tls_ready", "TLS 1.3 configuration initialized");
    }
#endif

    log_info("coordinator_listening",
             "Listening on %s:%d",
             bind_addr,
             port);


    /*
     * Metrics and health listener. Non-blocking and bounded: a
     * client that connects and never sends a request occupies
     * one of METRICS_HTTP_MAX_CONNS slots for at most
     * METRICS_HTTP_IDLE_TIMEOUT_SECONDS and never stalls the
     * coordinator event loop.
     */
    struct MetricsHttpServer metrics;
    int metrics_port = metrics_port_from_env();

    if (!metrics_http_init(&metrics, metrics_port))
    {
        log_error("metrics_init_failed",
                  "Could not initialize the metrics listener");
        close(server_socket);
        wal_close(&runtime->wal);
        pool_destroy(&pool);
        return 0;
    }

    /*
     * Phase 6: High Availability.
     * If IDR_HA_ENABLED=1, initialize and start the HA subsystem.
     * The HA peer port is separate from the client/worker port.
     */
    runtime->ha = NULL;
    if (ha_is_enabled())
    {
        struct HaContext *ha = malloc(sizeof(struct HaContext));
        if (!ha)
        {
            log_error("ha_alloc_failed", "Could not allocate HA context");
            metrics_http_destroy(&metrics);
            close(server_socket);
            wal_close(&runtime->wal);
            pool_destroy(&pool);
            return 0;
        }

        int election_timeout = ha_get_election_timeout_ms();
        int heartbeat_ms = ha_get_heartbeat_interval_ms();
        int repl_timeout = ha_get_replication_timeout_ms();
        int max_entries = ha_get_max_log_entries_per_msg();
        int quorum = ha_get_quorum();
        int node_id = ha_get_node_id();
        const char *peers = ha_get_peers();
        int peer_port = ha_get_peer_port();
        const char *ha_bind = ha_get_bind_addr();

        if (!ha_init(ha, &runtime->wal, wal_path,
                     ha_bind, peer_port, node_id, peers,
                     election_timeout, heartbeat_ms, repl_timeout,
                     max_entries, quorum))
        {
            log_error("ha_init_failed", "HA initialization failed");
            free(ha);
            metrics_http_destroy(&metrics);
            close(server_socket);
            wal_close(&runtime->wal);
            pool_destroy(&pool);
            return 0;
        }

        runtime->ha = ha;
        ha_seed_from_wal(ha, &runtime->wal);

        if (!ha_start(ha))
        {
            log_error("ha_start_failed", "Could not start HA peer listener");
            ha_stop(ha);
            free(ha);
            runtime->ha = NULL;
            metrics_http_destroy(&metrics);
            close(server_socket);
            wal_close(&runtime->wal);
            pool_destroy(&pool);
            return 0;
        }

        log_info("ha_started", "node_id=%d peer_port=%d state=%s",
                 node_id, peer_port, ha_state_str(ha->state));
    }

    size_t max_pollfds = pool_capacity + METRICS_HTTP_MAX_CONNS + 3;
    struct pollfd *pollfds = calloc(max_pollfds, sizeof(struct pollfd));
    if (pollfds == NULL)
    {
        log_error("pollfds_alloc_failed", "Failed to allocate pollfd array");
        close(server_socket);
        metrics_http_destroy(&metrics);
        wal_close(&runtime->wal);
        pool_destroy(&pool);
        return 0;
    }

    int shutting_down = 0;
    int drain_timed_out = 0;
    int drain_timeout_seconds = drain_timeout_from_env();
    time_t drain_deadline = 0;

    while (1)
    {
        /*
         * Turn SIGTERM/SIGINT into a graceful drain: stop
         * accepting connections and new submissions, let
         * in-flight work finish (bounded by the drain
         * timeout), then snapshot and exit.
         */
        if (g_shutdown_requested && !shutting_down)
        {
            shutting_down = 1;
            runtime->draining = 1;
            runtime->ready = 0;
            drain_deadline = time(NULL) + drain_timeout_seconds;

            log_info("shutdown_requested",
                     "Shutdown signal received; draining "
                     "(timeout %d s, queue=%d, inflight=%d)",
                     drain_timeout_seconds,
                     runtime->task_manager != NULL ?
                         runtime->task_manager->queue.count : 0,
                     count_inflight_tasks(&in_flight));

            if (server_socket >= 0)
            {
                close(server_socket);
                server_socket = -1;
            }

            metrics_http_stop(&metrics);
        }

        int nfds = 0;
        int server_offset = -1;

        if (server_socket >= 0)
        {
            server_offset = nfds;
            pollfds[nfds].fd = server_socket;
            pollfds[nfds].events = POLLIN;
            pollfds[nfds].revents = 0;
            nfds++;
        }

        int pool_offset = nfds;
        int pool_nfds = pool_build_pollfds(&pool,
                                           pollfds + pool_offset,
                                           (int)max_pollfds - pool_offset);
        nfds += pool_nfds;

        int metrics_offset = nfds;
        int metrics_nfds = metrics_http_append_pollfds(
            &metrics, pollfds, metrics_offset,
            (int)max_pollfds - metrics_offset);
        nfds += metrics_nfds;

        int poll_timeout_ms = shutting_down ? 100 : 500;
        uint64_t wait_now=idr_event_now_ms();
        for (size_t j=0;j<pool.capacity;j++) {
            struct Connection *c=&pool.conns[j];
            if (c->fd<0 || !c->wait_worker_id) continue;
            uint64_t left=wait_now && c->wait_deadline_ms>wait_now?c->wait_deadline_ms-wait_now:0;
            if (left<(uint64_t)poll_timeout_ms) poll_timeout_ms=(int)left;
        }
        /* A busy-worker forecast may expire without socket traffic. If
         * an event waiter is blocked by prospective placement, wake at
         * the earliest live forecast expiry instead of the 500 ms tick. */
        int parked=0;
        for (size_t j=0;j<pool.capacity;j++)
            if (pool.conns[j].fd>=0 && pool.conns[j].wait_worker_id) { parked=1; break; }
        if (parked && runtime->scheduler->auto_profile.count && runtime->task_manager->queue.count) {
            double now=get_monotonic_time();
            for (size_t j=0;j<in_flight.capacity;j++) {
                const struct InFlightEntry *e=&in_flight.entries[j];
                uint64_t remaining=0;
                if (e->in_use && idr_auto_remaining(e->task.auto_prediction_us,e->task.metrics.start_time,now,&remaining)) {
                    uint64_t ms=(remaining+999)/1000;
                    if (ms<(uint64_t)poll_timeout_ms) poll_timeout_ms=(int)ms;
                }
            }
        }
        int poll_result = poll(pollfds, nfds, poll_timeout_ms);

        if (poll_result < 0)
        {
            if (errno == EINTR) continue;
            perror("poll");
            continue;
        }

        /* Phase 6: HA polling (leader election, replication, heartbeats). */
        if (runtime->ha)
        {
            if (!ha_poll(runtime->ha, poll_timeout_ms))
            {
                log_error("ha_poll_failed", "HA subsystem stopped unexpectedly");
                break;
            }
        }

        if (server_offset >= 0 &&
            (pollfds[server_offset].revents & POLLIN))
        {
            while (1)
            {
                struct sockaddr_in client_address;
                socklen_t client_length = sizeof(client_address);

                int client_socket = accept(
                    server_socket,
                    (struct sockaddr *)&client_address,
                    &client_length);

                if (client_socket < 0)
                {
                    if (errno == EAGAIN ||
                        errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    perror("accept");
                    break;
                }

                log_debug("connection_accepted",
                          "Connection accepted.");

#if IDR_TLS_MBEDTLS
                if (tls_config != NULL)
                {
                    struct TlsContext *tls_ctx = tls_context_new(tls_config, client_socket, 1);
                    if (tls_ctx == NULL)
                    {
                        log_warn("tls_context_failed",
                                 "Failed to create TLS context; closing connection.");
                        close(client_socket);
                        continue;
                    }

                    int handshake_done = 0;
                    int handshake_failed = 0;

                    while (!handshake_done)
                    {
                        int ret = tls_handshake(tls_ctx);
                        if (ret == 1)
                        {
                            handshake_done = 1;
                            log_info("tls_handshake_complete",
                                     "TLS handshake completed. Peer: %s, Version: %s, Cipher: %s",
                                     tls_get_peer_subject(tls_ctx),
                                     tls_get_version(tls_ctx),
                                     tls_get_cipher(tls_ctx));
                        }
                        else if (errno == EAGAIN)
                        {
                            short expected_events = POLLIN;

                            if (ret == 0)
                            {
                                expected_events = POLLIN | POLLOUT;
                            }

                            struct pollfd pfd = {
                                .fd = client_socket,
                                .events = expected_events,
                                .revents = 0
                            };

                            int wait_result = poll(&pfd, 1, 1000);
                            if (wait_result < 0)
                            {
                                if (errno == EINTR) continue;
                                log_error("tls_poll_failed", "poll failed: %s", strerror(errno));
                                handshake_failed = 1;
                                break;
                            }

                            if (wait_result == 0)
                            {
                                log_error("tls_handshake_timeout", "TLS handshake timeout");
                                handshake_failed = 1;
                                break;
                            }
                        }
                        else
                        {
                            log_error("tls_handshake_failed",
                                      "TLS handshake failed: %s", strerror(errno));
                            handshake_failed = 1;
                            break;
                        }
                    }

                    if (handshake_failed)
                    {
                        tls_context_free(tls_ctx);
                        close(client_socket);
                        continue;
                    }

                    int idx = pool_add(&pool, client_socket);
                    if (idx >= 0)
                    {
                        pool.conns[idx].tls_ctx = tls_ctx;
                        pool.conns[idx].tls_handshake_done = 1;
                        pool.conns[idx].corr_id = ++g_connection_counter;
                        log_debug("connection_added_to_pool",
                                  "Connection added to pool with TLS.");
                    }
                    else
                    {
                        log_warn("pool_full", "Connection pool full; rejecting TLS connection.");
                        tls_context_free(tls_ctx);
                    }
                }
                else
#endif
                {
                    int idx = pool_add(&pool, client_socket);
                    if (idx < 0)
                    {
                        log_warn("pool_full",
                                 "Connection pool full; rejecting.");
                        close(client_socket);
                    }
                    else
                    {
                        pool.conns[idx].corr_id = ++g_connection_counter;
                    }
                }
            }
        }

        if (metrics_nfds > 0)
        {
            metrics_http_handle_poll(&metrics, runtime, &in_flight,
                                     runtime->draining, runtime->ready,
                                     pollfds, metrics_offset, metrics_nfds);
        }

        for (int i = pool_offset; i < pool_offset + pool_nfds; i++)
        {
            short revents = pollfds[i].revents;

            if (!(revents & (POLLIN | POLLOUT | POLLHUP | POLLERR)))
            {
                continue;
            }

            int slot = -1;

            for (size_t j = 0; j < pool.capacity; j++)
            {
                if (pool.conns[j].fd == pollfds[i].fd)
                {
                    slot = (int)j;
                    break;
                }
            }

            if (slot < 0) continue;

            /* Wait is a single outstanding RPC. A disconnect or another
             * inbound frame cancels it before any task can be reserved. */
            if (pool.conns[slot].wait_worker_id && (revents & (POLLIN|POLLHUP|POLLERR))) {
                pool_remove(&pool,slot);
                continue;
            }
            int remove_conn = 0;

            if ((revents & (POLLIN | POLLHUP | POLLERR)) ||
                ((revents & POLLOUT) && pool.conns[slot].expected != 0 &&
                 pool.conns[slot].received >= pool.conns[slot].expected))
            {
                /*
                 * Drain every complete frame already buffered on
                 * this connection, not just one per poll event.
                 * This is what keeps a persistent connection in
                 * sync when a client pipelines requests.
                 */
                while (!remove_conn)
                {
                    int step = pool_step(&pool.conns[slot]);

                    if (step < 0)
                    {
                        pool_remove(&pool, slot);
                        remove_conn = 1;
                        break;
                    }

                    if (step == 0)
                    {
                        break;
                    }

                    /*
                     * A previous response is still queued. Make
                     * its WAL record durable and send it before
                     * handling the next request, so one connection
                     * never needs two responses in flight.
                     */
                    if (pool.conns[slot].send_offset <
                        pool.conns[slot].send_length)
                    {
                        if (!wal_batch_flush(&runtime->wal) ||
                            !pool_flush(&pool.conns[slot]))
                        {
                            pool_remove(&pool, slot);
                            remove_conn = 1;
                            break;
                        }

                        if (pool.conns[slot].send_offset <
                            pool.conns[slot].send_length)
                        {
                            /* Socket is backed up; wait for POLLOUT. */
                            break;
                        }
                    }

                    char payload[NETWORK_MAX_MESSAGE_SIZE + 1];
                    if (!pool_copy_payload(&pool.conns[slot], payload, sizeof(payload)))
                    {
                        pool_remove(&pool, slot);
                        remove_conn = 1;
                        break;
                    }

                    set_connection_correlation(&pool.conns[slot]);

                    handle_worker_message(runtime,
                                          &in_flight,
                                          &pool,
                                          &pool.conns[slot],
                                          payload);

                    log_set_correlation(NULL);

                    /* For persistent connections, don't close after one request.
                     * The connection will be closed by pool_expire_idle after
                     * CONNECTION_IDLE_TIMEOUT_SECONDS of inactivity. */
                    pool.conns[slot].last_activity = time(NULL);

                    if (!pool_consume_message(&pool.conns[slot]))
                    {
                        pool_remove(&pool, slot);
                        remove_conn = 1;
                        break;
                    }

                    if (pool.conns[slot].wait_worker_id) {
                        if (pool.conns[slot].received || (revents & (POLLHUP|POLLERR))) {
                            pool_remove(&pool,slot);
                            remove_conn=1;
                        }
                        break;
                    }
                    if (pool.conns[slot].expected == 0 ||
                        pool.conns[slot].received <
                        pool.conns[slot].expected)
                    {
                        break;
                    }
                }
            }

            if (remove_conn)
            {
                continue;
            }
        }

        service_event_waiters(runtime,&in_flight,&pool);

        /*
         * Group commit: records appended while handling this
         * batch of ready connections share one write and one
         * fsync. WAL-backed responses are queued with
         * pool_queue_message, so no acknowledgement is sent
         * before its record is durable.
         */
        int batch_failed = 0;
        size_t pending_records = runtime->wal.batch_records;

        if (runtime->wal.batch_records > 0 &&
            !wal_batch_flush(&runtime->wal))
        {
            log_error("wal_group_commit_failed",
                      "Group commit failed while flushing %zu "
                      "record(s); dropping connections with "
                      "unacknowledged responses.",
                      runtime->wal.batch_records);
            batch_failed = 1;
        }

        /*
         * Phase 6: if this node is the HA leader, replicate the
         * committed range to followers so the addressing state
         * machine survives a leader failure.
         */
        if (!batch_failed && pending_records > 0 && runtime->ha != NULL)
        {
            ha_on_wal_appended(runtime->ha, runtime->wal.next_lsn - 1);
        }

        for (size_t j = 0; j < pool.capacity; j++)
        {
            struct Connection *c = &pool.conns[j];

            if (c->fd < 0)
            {
                continue;
            }

            if (batch_failed)
            {
                if (c->send_offset < c->send_length)
                {
                    pool_remove(&pool, (int)j);
                }
                continue;
            }

            if (c->send_offset < c->send_length)
            {
                if (!pool_flush(c))
                {
                    pool_remove(&pool, (int)j);
                    continue;
                }
            }

            if (c->closing_after_flush &&
                c->send_offset == c->send_length)
            {
                pool_remove(&pool, (int)j);
            }
        }

        int expired = pool_expire_idle(&pool);

        if (expired > 0)
        {
            log_info("idle_connections_closed",
                     "Idle connections closed: %d", expired);
        }

        int stale_workers = mark_stale_workers(&runtime->registry);

        if (stale_workers > 0)
        {
            log_info("workers_marked_unavailable",
                     "Workers marked unavailable: %d",
                     stale_workers);
        }

        int reaped = coordinator_reap_dead_worker_tasks(
            runtime, &in_flight);

        if (reaped > 0)
        {
            log_info("in_flight_reaped",
                     "Reaped in-flight tasks from unavailable workers: %d",
                     reaped);
        }

        int unaccepted = coordinator_reap_unaccepted_tasks(
            runtime, &in_flight);

        if (unaccepted > 0)
        {
            log_info("unaccepted_reaped",
                     "Reaped in-flight tasks with no TASK_ACCEPT: %d",
                     unaccepted);
        }

        /*
         * Snapshot on the WAL policy's schedule. The snapshot
         * covers every record written before this point and
         * lets old segments be truncated, so the on-disk log
         * stays bounded over an unbounded task stream.
         */
        if (recovery_snapshot_due(&runtime->wal))
        {
            if (!recovery_take_snapshot(runtime,
                                        &in_flight,
                                        &runtime->wal))
            {
                log_warn("snapshot_failed",
                         "Periodic snapshot failed; the WAL remains "
                         "the source of truth and the next attempt "
                         "will retry");
            }
        }

        metrics_http_expire(&metrics, time(NULL));

        /*
         * Graceful drain completion: exit once the queue and the
         * in-flight table are empty, or when the drain deadline
         * passes. Queued work survives in the WAL either way.
         */
        if (shutting_down)
        {
            int queue_depth = runtime->task_manager != NULL ?
                              runtime->task_manager->queue.count : 0;
            int inflight_now = count_inflight_tasks(&in_flight);

            if (queue_depth == 0 && inflight_now == 0)
            {
                log_info("drain_complete",
                         "Drained cleanly (queue=0, inflight=0)");
                break;
            }

            if (time(NULL) >= drain_deadline)
            {
                drain_timed_out = 1;
                log_warn("drain_timeout",
                         "Drain deadline reached with queue=%d "
                         "inflight=%d; remaining work stays durable "
                         "in the WAL",
                         queue_depth, inflight_now);
                break;
            }
        }
    }

    /*
     * Final durability step: flush any staged records and take a
     * snapshot so the next start replays as little as possible.
     */
    if (runtime->wal.fd >= 0)
    {
        if (runtime->wal.batch_records > 0 &&
            !wal_batch_flush(&runtime->wal))
        {
            log_warn("shutdown_wal_flush_failed",
                     "Could not flush the final WAL batch");
        }

        if (!recovery_take_snapshot(runtime, &in_flight, &runtime->wal))
        {
            log_warn("shutdown_snapshot_failed",
                     "Could not write the final snapshot; the WAL "
                     "remains the source of truth");
        }
    }

    if (server_socket >= 0)
    {
        close(server_socket);
    }

    metrics_http_destroy(&metrics);

    wal_close(&runtime->wal);
    runtime->scheduler->inflight=NULL;
    coordinator_tasks_destroy(&in_flight);

#if IDR_TLS_MBEDTLS
    if (tls_config != NULL)
    {
        tls_config_free(tls_config);
        tls_config = NULL;
    }
#endif

    policy_destroy();

    if (runtime->ha)
    {
        ha_stop(runtime->ha);
        free(runtime->ha);
        runtime->ha = NULL;
    }

    pool_destroy(&pool);
    free(pollfds);

    log_info("shutdown_complete",
             "Coordinator stopped%s",
             drain_timed_out ? " after drain timeout" : "");

    return 1;
}
