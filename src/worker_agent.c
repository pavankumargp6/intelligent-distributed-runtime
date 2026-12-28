#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <poll.h>
#include <limits.h>

#include "worker.h"
#include "persistent_worker.h"
#include "persistent_protocol.h"
#include "event_dispatch.h"
#include "auth_config.h"
#include "workload_routing.h"
#include "worker_connection.h"
#include "worker_registration_client.h"
#include "worker_task_client.h"
#include "task.h"
#include "task_executor.h"
#include "log.h"
#include "worker_registry.h"
#include "runtime_endpoint.h"

#ifndef IDR_VERSION
#define IDR_VERSION "dev"
#endif

/*
 * Coordinator host this agent dials. Resolved from
 * IDR_COORDINATOR_HOST in main() and inherited by forked task
 * children, so it is safe to use from run_task_in_child().
 */
static const char *g_runtime_host = DEFAULT_RUNTIME_HOST;

#define DEFAULT_AGENT_INTERVAL_SECONDS 0
#define RETRY_INTERVAL_SECONDS 3

/* Workers in integration tests are normally terminated by signals, while
 * result children use _exit(). Neither path guarantees gcov's exit hook.
 * Save real counters at normal execution boundaries in coverage builds
 * only; never call libgcov from a signal handler. Reset after each dump so
 * subsequent checkpoints do not merge the same counts again. */
#ifdef IDR_GCOV_CHECKPOINTS
#include <gcov.h>
#define IDR_COVERAGE_CHECKPOINT() do { __gcov_dump(); __gcov_reset(); } while (0)
#else
#define IDR_COVERAGE_CHECKPOINT() ((void)0)
#endif

/*
 * Number of task children that are still alive.
 *
 * Incremented by the parent immediately before fork() and
 * decremented by the SIGCHLD handler. The increment happens
 * before the child can possibly exit, so the handler never
 * sees a child it did not count.
 */
static volatile sig_atomic_t g_child_count = 0;

/*
 * Reap every exited child and keep the live count accurate.
 *
 * waitpid() and this bookkeeping are async-signal-safe. The
 * handler deliberately does not log: logging from a signal
 * handler can deadlock on the log mutex.
 */
static void reap_task_children(int signo)
{
    (void)signo;
    int saved_errno = errno;

    while (waitpid(-1, NULL, WNOHANG) > 0)
    {
        if (g_child_count > 0)
        {
            g_child_count--;
        }
    }

    errno = saved_errno;
}

/*
 * Configurable agent cycle interval. The default is 0, so the
 * worker spin-polls the coordinator for tasks as fast as the
 * event loop allows. Set IDR_AGENT_INTERVAL_SECONDS to a positive
 * value to throttle the poll rate (the scheduler fairness test uses
 * 1 s so two workers split a batch deterministically).
 */

static double parse_agent_interval(void);
static void sleep_seconds(double seconds);

static double parse_agent_interval(void)
{
    const char *env = getenv("IDR_AGENT_INTERVAL_SECONDS");

    if (env == NULL || env[0] == '\0')
    {
        return (double)DEFAULT_AGENT_INTERVAL_SECONDS;
    }

    char *end = NULL;
    double parsed = strtod(env, &end);

    if (end == env || *end != '\0' ||
        parsed < 0.0 || parsed > 3600.0)
    {
        fprintf(stderr,
                "warning: IDR_AGENT_INTERVAL_SECONDS=%s is invalid; "
                "using default %d\n",
                env,
                DEFAULT_AGENT_INTERVAL_SECONDS);
        return (double)DEFAULT_AGENT_INTERVAL_SECONDS;
    }

    return parsed;
}

static void sleep_seconds(double seconds)
{
    if (seconds <= 0.0)
    {
        return;
    }

    struct timespec ts;
    ts.tv_sec = (time_t)seconds;
    ts.tv_nsec = (long)((seconds - (double)ts.tv_sec) * 1e9);

    if (ts.tv_nsec < 0)
    {
        ts.tv_nsec = 0;
    }

    struct timespec rem = {0};

    while (nanosleep(&ts, &rem) != 0)
    {
        if (errno != EINTR)
        {
            break;
        }
        ts = rem;
    }
}

static void run_task_in_child(const struct Worker *worker,
                              const struct Task *assigned)
{
    signal(SIGCHLD, SIG_DFL);
    struct Task task = *assigned;

    int finished = start_task(&task);

    if (!finished)
    {
        log_error("task_start_failed",
                  "[task %d] start_task failed.",
                  task.id);
    }
    else if (!wait_for_task(&task))
    {
        log_error("task_wait_failed",
                  "[task %d] wait_for_task failed.",
                  task.id);
        finished = 0;
    }

    /*
     * A task that could not be started or waited on is still a
     * task the coordinator has marked in-flight. Report a failed
     * result instead of exiting silently: otherwise the entry
     * stays in flight as long as this worker heartbeats, and the
     * client sees QUERY_PENDING forever. Both start_task() and
     * wait_for_task() set state and exit_status on failure; the
     * guards below only cover a partial update.
     */
    if (!finished && task.state != TASK_FAILED &&
        task.state != TASK_TIMED_OUT &&
        task.state != TASK_COMPLETED)
    {
        task.state = TASK_FAILED;
        task.exit_status = -1;
    }

    log_info("task_finished",
             "[task %d] finished: pid=%d exit_status=%d state=%d",
             task.id,
             task.pid,
             task.exit_status,
             task.state);

    if (!send_task_result_to_runtime(worker,
                                     g_runtime_host,
                                     &task))
    {
        log_error("task_result_report_failed",
                  "[task %d] could not report result to coordinator.",
                  task.id);
        IDR_COVERAGE_CHECKPOINT();
        _exit(1);
    }

    log_info("task_result_reported",
             "[task %d] result reported.",
             task.id);

    IDR_COVERAGE_CHECKPOINT();
    _exit(0);
}

/* One-shot event mode uses a pidfd readiness notification, not the legacy
 * task wait polling cadence. The main agent owns the child, sends bounded
 * active heartbeats, and reports the result over its correlated connection.
 * No new lease is taken until the durable result ACK is received. */
static int event_pidfd(pid_t pid)
{
#ifdef SYS_pidfd_open
    return (int)syscall(SYS_pidfd_open,pid,0);
#else
    (void)pid;
    errno=ENOSYS;
    return -1;
#endif
}

static int run_event_task(struct WorkerConnection *conn,struct Worker *worker,
                          struct Task *task)
{
    uint64_t start=idr_event_now_ms();
    if (!start || !start_task(task)) {
        abort_task(task,TASK_FAILED);
        return worker_send_result(conn,worker,task);
    }
    int fd=event_pidfd(task->pid);
    if (fd<0) {
        abort_task(task,TASK_FAILED);
        return worker_send_result(conn,worker,task);
    }
    uint64_t deadline=task->timeout_seconds>0
        ? start+(uint64_t)task->timeout_seconds*1000 : UINT64_MAX;
    uint64_t heartbeat=start+1000;
    for (;;) {
        uint64_t now=idr_event_now_ms();
        if (!now) { abort_task(task,TASK_FAILED); break; }
        uint64_t next=deadline<heartbeat?deadline:heartbeat;
        int wait=next>now?(int)(next-now):0; /* at most one second */
        struct pollfd pfd={.fd=fd,.events=POLLIN};
        int rc=poll(&pfd,1,wait);
        if (rc<0 && errno==EINTR) continue;
        if (rc<0 || (rc>0 && !(pfd.revents&POLLIN))) {
            abort_task(task,TASK_FAILED); break;
        }
        if (rc>0) {
            /* The child has exited and SIGCHLD is not auto-reaped. The
             * existing executor collects status without a polling delay. */
            if (!wait_for_task(task)) abort_task(task,TASK_FAILED);
            break;
        }
        now=idr_event_now_ms();
        if (!now) { abort_task(task,TASK_FAILED); break; }
        if (now>=deadline) { abort_task(task,TASK_TIMED_OUT); break; }
        if (now>=heartbeat) {
            if (worker_heartbeat(conn,worker,1,1)<=0) {
                abort_task(task,TASK_FAILED);
                close(fd);
                /* Coordinator state is uncertain; stop instead of claiming
                 * another lease or re-registering while the child is alive. */
                return 0;
            }
            heartbeat=idr_event_now_ms()+1000;
        }
    }
    close(fd);
    log_info("event_oneshot_result","task_id=%d epoch=%d state=%d exit=%d",
             task->id,task->epoch,task->state,task->exit_status);
    return worker_send_result(conn,worker,task);
}

/* Like the baseline task child, report on a fresh connection with a
 * child-local replay cache. Only this reporting child is forked; it never
 * owns CUDA and must not inherit the service/control sockets. The agent
 * waits for the durable ACK before releasing its local slot. */
static int report_persistent_result(const struct Worker *worker,const struct Task *task,
                                    int control_fd,int service_fd)
{
    pid_t pid=fork();
    if (pid<0) return 0;
    if (pid==0) {
        if (control_fd>=0) close(control_fd);
        if (service_fd>=0) close(service_fd);
        int result=send_task_result_to_runtime(worker,g_runtime_host,task)?0:1;
        IDR_COVERAGE_CHECKPOINT();
        _exit(result);
    }
    int status=0;
    pid_t done;
    do { done=waitpid(pid,&status,0); } while (done<0 && errno==EINTR);
    return done==pid && WIFEXITED(status) && WEXITSTATUS(status)==0;
}

/* Run the trusted, explicitly configured workload executable with its
 * native CUDA probe. No shell, no CPU fallback, bounded startup wait.
 * Called before installing the task-child reaper. */
static int probe_workload_worker(const char *path, int cuda)
{
    if (!(cuda ? idr_cuda_path_valid(path) : idr_cpu_path_valid(path)) || access(path, X_OK) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        if (cuda) execl(path, path, "--probe", "cuda", "0", (char *)NULL);
        else execl(path, path, "--probe", "cpu", (char *)NULL);
        _exit(127);
    }
    for (unsigned i = 0; i < 200; ++i) {
        int status;
        pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        if (done < 0 && errno != EINTR) return 0;
        sleep_seconds(0.05);
    }
    (void)kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    return 0;
}

/* The trusted native probe emits a bounded decimal-only result. On error,
 * timeout, malformed output or unsupported executable, refuse registration. */
static int probe_gpu_memory(const char *path,uint64_t configured,uint64_t *budget)
{
    if (!idr_cuda_path_valid(path) || access(path,X_OK)!=0) return 0;
    int fds[2];
    if (pipe(fds)!=0) return 0;
    pid_t pid=fork();
    if (pid<0) { close(fds[0]); close(fds[1]); return 0; }
    if (pid==0) {
        close(fds[0]);
        if (dup2(fds[1],STDOUT_FILENO)<0) _exit(127);
        close(fds[1]);
        execl(path,path,"--memory-probe","cuda","0",(char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    int ok=0;
    for (unsigned i=0;i<200;i++) {
        int status;
        pid_t done=waitpid(pid,&status,WNOHANG);
        if (done==pid) {
            if (WIFEXITED(status) && WEXITSTATUS(status)==0) {
                char buf[128];
                ssize_t n=read(fds[0],buf,sizeof(buf)-1);
                if (n>0 && buf[n-1]=='\n' && n<(ssize_t)sizeof(buf)-1) {
                    buf[n-1]='\0';
                    char *a=strchr(buf,'|'), *b=a?strchr(a+1,'|'):NULL, *c=b?strchr(b+1,'|'):NULL;
                    if (a && b && c) {
                        *a=*b=*c='\0';
                        uint64_t total,free_bytes,reported,expected;
                        ok=!strcmp(buf,"CUDA_MEM_V1") && idr_gpu_u64(a+1,&total) &&
                            idr_gpu_u64(b+1,&free_bytes) && idr_gpu_u64(c+1,&reported) &&
                            idr_gpu_effective_budget(configured,total,free_bytes,&expected) && reported==expected;
                        if (ok) {
                            *budget=reported;
                            log_info("gpu_memory_probe","total_bytes=%llu free_bytes=%llu budget_bytes=%llu",
                                (unsigned long long)total,(unsigned long long)free_bytes,(unsigned long long)reported);
                        }
                    }
                }
            }
            close(fds[0]); return ok;
        }
        if (done<0 && errno!=EINTR) { close(fds[0]); return 0; }
        sleep_seconds(0.05);
    }
    (void)kill(pid,SIGKILL);
    while (waitpid(pid,NULL,0)<0 && errno==EINTR) {}
    close(fds[0]); return 0;
}

int main(int argc, char *argv[])
{
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (argc == 2 &&
        (strcmp(argv[1], "--version") == 0 ||
         strcmp(argv[1], "-V") == 0))
    {
        printf("worker_agent (IDR) %s\n", IDR_VERSION);
        return 0;
    }

    log_init();

    /*
     * Resolve the coordinator endpoint once. The host is used by
     * every outbound call (registration, heartbeat, task poll,
     * accept, result); the port is read by the client helpers.
     */
    g_runtime_host = runtime_connect_host();

    int connect_port = runtime_connect_port();

    if (connect_port < 0)
    {
        fprintf(stderr,
                "IDR_COORDINATOR_PORT must be an integer "
                "between 1 and 65535.\n");
        return 1;
    }

    if (argc != 2)
    {
        fprintf(stderr, "Usage: %s <worker_id>\n", argv[0]);
        return 1;
    }

    char *end = NULL;
    long parsed_id = strtol(argv[1], &end, 10);

    if (end == argv[1] || *end != '\0' ||
        parsed_id <= 0 || parsed_id > 2147483647L)
    {
        fprintf(stderr, "Worker ID must be a positive integer.\n");
        return 1;
    }

    struct Worker worker;

    if (!initialize_worker(&worker, (int)parsed_id))
    {
        log_error("worker_init_failed", "Failed to initialize worker.");
        return 1;
    }

    const char *cuda_path = getenv("IDR_CUDA_WORKLOAD_BINARY");
    const char *cpu_path = getenv("IDR_CPU_WORKLOAD_BINARY");
    const char *memory_cap=getenv(IDR_GPU_MEMORY_ENV);
    uint64_t configured=0;
    const char *persistent_env=getenv(IDR_PERSISTENT_ENV);
    int persistent=persistent_env && !strcmp(persistent_env,"1");
    struct PersistentWorker service=IDR_PERSISTENT_INIT;
    const char *event_env=getenv(IDR_EVENT_ENV);
    int event_dispatch=event_env && !strcmp(event_env,"1");
    /* Current event protocol deliberately uses the existing shared-worker
     * secret model. Do not silently fall back to an insecure or legacy peer. */
    if ((event_env && strcmp(event_env,"0") && !event_dispatch) ||
        (event_dispatch && (!(persistent || (cpu_path && *cpu_path) ||
                            (cuda_path && *cuda_path && memory_cap)) ||
                            !auth_config_init() || !auth_config_is_secure() ||
                            !auth_config_worker_secret(worker.id) || !auth_config_worker_secret(0) ||
                            strcmp(auth_config_worker_secret(worker.id),auth_config_worker_secret(0))))) {
        log_error("event_config_invalid","Event dispatch requires a dedicated CPU or budgeted CUDA worker with shared-secret authentication.");
        return 1;
    }
    if ((persistent_env && strcmp(persistent_env,"0") && !persistent) ||
        (persistent && (!(cuda_path && *cuda_path) || !memory_cap ||
         getenv("IDR_SANDBOX_DIR") || getenv("IDR_RLIMITS") ||
         getenv("IDR_SECCOMP") || getenv("IDR_CGROUP_PATH") ||
         getenv("IDR_TEST_FAIL_START")))) {
        log_error("persistent_cuda_config_invalid","Persistent mode requires a budgeted dedicated CUDA worker without task sandbox/rlimit/seccomp/cgroup or start-failure hook.");
        return 1;
    }
    if (memory_cap && (!(cuda_path && *cuda_path) || !idr_gpu_u64(memory_cap,&configured) || !configured)) {
        log_error("gpu_memory_config_invalid","A positive byte budget requires a dedicated CUDA worker.");
        return 1;
    }
    const char *stream_env=getenv(IDR_STREAM_SLOTS_ENV);
    uint64_t slots=0;
    if (stream_env && (!idr_gpu_u64(stream_env,&slots) || !slots || slots>IDR_STREAM_MAX_SLOTS ||
        !persistent || !event_dispatch || configured<8 || configured>IDR_STREAM_MAX_BUDGET || !cuda_path || !*cuda_path)) {
        log_error("stream_config_invalid","Stream mode requires authenticated event dispatch, 1 or 2 slots and 8..64MiB byte budget.");
        return 1;
    }
    service.stream_slots=(int)slots;
    worker.cuda_stream_slots=(int)slots;
    if (cuda_path && *cuda_path && cpu_path && *cpu_path) {
        log_error("workload_capability_conflict","Choose one dedicated backend.");
        return 1;
    }
    if (cpu_path && *cpu_path) {
        if (!probe_workload_worker(cpu_path,0)) {
            log_error("cpu_capability_unavailable","Native CPU probe failed; refusing registration.");
            return 1;
        }
        strcpy(worker.cpu_workload_path,cpu_path);
    }
    if (cuda_path != NULL && *cuda_path) {
        if (persistent ? !idr_persistent_start(&service,cuda_path,-1,configured,&worker.gpu_memory_budget_bytes) :
            memory_cap ? !probe_gpu_memory(cuda_path,configured,&worker.gpu_memory_budget_bytes) : !probe_workload_worker(cuda_path,1)) {
            log_error("cuda_capability_unavailable",
                      "Configured CUDA v1 workload probe failed; refusing to register.");
            return 1;
        }
        strcpy(worker.cuda_workload_path, cuda_path);
    }

    /*
     * The worker agent forks one child per task. The SIGCHLD
     * handler reaps children as they exit and keeps
     * g_child_count equal to the number of tasks this agent is
     * actually running. That count - not a monotonically
     * increasing counter - is what the coordinator sees in
     * heartbeats.
     */
    struct sigaction child_action;
    memset(&child_action, 0, sizeof(child_action));
    child_action.sa_handler = reap_task_children;
    sigemptyset(&child_action.sa_mask);
    child_action.sa_flags = SA_RESTART | SA_NOCLDSTOP;

    if (persistent || event_dispatch) child_action.sa_handler=SIG_DFL;
    if (event_dispatch && !persistent) {
        int pidfd=event_pidfd(getpid());
        if (pidfd<0) {
            log_error("event_pidfd_unavailable","One-shot event dispatch requires Linux pidfd_open.");
            return 1;
        }
        close(pidfd);
    }
    if (sigaction(SIGCHLD, &child_action, NULL) != 0)
    {
        perror("sigaction");
        return 1;
    }

    /*
     * The count of live task children is the worker-side view
     * of its load. The coordinator remains the admission
     * authority (it reserves slots at dispatch), but the agent
     * also refuses to poll for another task once it is at its
     * local cap.
     */
    int max_running_tasks = DEFAULT_WORKER_MAX_TASKS;

    const char *env_max = getenv("IDR_WORKER_MAX_TASKS");
    if (env_max != NULL && env_max[0] != '\0')
    {
        char *end = NULL;
        long parsed = strtol(env_max, &end, 10);
        if (end != env_max && end != NULL && *end == '\0' &&
            parsed > 0)
        {
            max_running_tasks = (int)parsed;
        }
    }

    if (idr_dedicated_worker(&worker)) {
        max_running_tasks = idr_dedicated_capacity(&worker);
        log_info("workload_capability_ready", "Dedicated %s worker, %d slot(s).", worker.cuda_stream_slots?"CUDA_STREAM_V1":worker.gpu_memory_budget_bytes?"CUDA_MEM_V1":worker.cuda_workload_path[0]?"CUDA_V1":"CPU_V1",max_running_tasks);
    }
    double agent_interval = parse_agent_interval();
    if (event_dispatch) {
        agent_interval=1.0; /* active-service heartbeat bound; never idle sleep */
        log_info("event_dispatch_enabled","Waiting for work on coordinator events.");
    }

    printf("\n========================================\n");
    printf("             WORKER AGENT\n");
    printf("========================================\n");
    printf("Worker ID        : %d\n", worker.id);
    printf("Coordinator      : %s:%d\n",
           g_runtime_host,
           connect_port);
    printf("Total CPU        : %.2f%%\n",
           worker.resources.total_cpu_percent);
    printf("Available CPU    : %.2f%%\n",
           worker.resources.available_cpu_percent);
    printf("Total Memory     : %ld MB\n",
           worker.resources.total_memory_mb);
    printf("Available Memory : %ld MB\n",
           worker.resources.available_memory_mb);
    printf("Cycle interval   : %.3f s\n", agent_interval);
    printf("Max tasks        : %d\n", max_running_tasks);
    printf("========================================\n");

    /*
     * One persistent coordinator connection carries registration,
     * heartbeats, task requests, and accepts. The per-task result
     * still uses its own connection because the task runs in a
     * forked child that must not share this socket.
     */
    struct WorkerConnection conn;
    memset(&conn, 0, sizeof(conn));
    conn.fd = -1;
    conn.event_dispatch=event_dispatch;

    int registered = 0, stream_empty=0;

    while (1)
    {
        double spent=0;
        if (persistent) {
            double wait=agent_interval;
            if (service.stream_slots && service.active<service.stream_slots)
                wait=stream_empty?0.02:0.0;
            spent=idr_persistent_wait(&service,wait);
            struct Task result;
            while (idr_persistent_poll(&service,&result)) {
                log_info("persistent_cuda_result","task_id=%d epoch=%d state=%d exit=%d",
                         result.id,result.epoch,result.state,result.exit_status);
                if (!(event_dispatch?worker_send_result(&conn,&worker,&result):
                      report_persistent_result(&worker,&result,conn.fd,service.fd))) {
                    /* Do not take another lease if completion is uncertain. */
                    idr_persistent_stop(&service);
                    return 1;
                }
                g_child_count=service.active;
                stream_empty=0;
                IDR_COVERAGE_CHECKPOINT();
            }
            if (service.pid<=0) {
                uint64_t budget=0;
                if (!idr_persistent_start(&service,cuda_path,conn.fd,configured,&budget) ||
                    budget<worker.gpu_memory_budget_bytes) {
                    log_error("persistent_cuda_restart_failed","Cannot restore advertised budget; stopping worker.");
                    idr_persistent_stop(&service);
                    worker_disconnect(&conn);
                    return 1;
                }
            }
        }
        if (!registered)
        {
            /* A dedicated GPU agent must not reset its leased slot while
             * a local task still runs, including after coordinator restart. */
            if (idr_dedicated_worker(&worker) && g_child_count > 0) {
                sleep_seconds(0.1);
                continue;
            }
            log_info("worker_registering",
                     "Registering worker %d with runtime...",
                     worker.id);

            if (!worker_connect(&conn,
                                g_runtime_host,
                                connect_port,
                                worker.id) ||
                !worker_register(&conn, &worker, max_running_tasks))
            {
                worker_disconnect(&conn);
                log_warn("worker_registration_failed",
                         "Registration failed. Retrying in %d seconds...",
                         RETRY_INTERVAL_SECONDS);
                sleep(RETRY_INTERVAL_SECONDS);
                continue;
            }

            registered = 1;
            log_info("worker_registered",
                     "Worker registered. Status: ACTIVE");
            IDR_COVERAGE_CHECKPOINT();
        }

        /* While active, the socket wait replaces polling sleep. If it
         * completed early, preserve the configured idle cadence. */
        if (!event_dispatch)
            sleep_seconds(persistent && service.active?0.0:agent_interval-spent);

        log_debug("heartbeat_sending",
                  "Sending heartbeat for worker %d...",
                  worker.id);

        int heartbeat = worker_heartbeat(&conn,
                                         &worker,
                                         (int)g_child_count,
                                         max_running_tasks);

        if (heartbeat <= 0)
        {
            worker_disconnect(&conn);

            /*
             * A transport failure (or a replayed ACK timestamp)
             * does not mean the coordinator forgot this worker:
             * retry the heartbeat on a fresh connection next
             * cycle without re-registering. A HEARTBEAT_REJECT
             * does mean the registry no longer knows us, so the
             * next cycle must register from scratch.
             */
            if (heartbeat < 0)
            {
                registered = 0;
                log_warn("heartbeat_rejected",
                         "Coordinator rejected worker %d. Re-registering.",
                         worker.id);
            }
            else
            {
                log_warn("heartbeat_failed",
                         "Heartbeat failed. Will retry on next cycle.");
            }

            sleep_seconds(1.0);
            continue;
        }

        log_debug("heartbeat_acked", "Heartbeat acknowledged.");

        /*
         * Do not ask for more work than this agent can run.
         * The coordinator also enforces the cap, but checking
         * locally avoids a pointless round trip on every cycle.
         */
        if ((int)g_child_count >= max_running_tasks)
        {
            log_debug("worker_at_capacity",
                      "Worker %d at capacity (%d/%d).",
                      worker.id,
                      (int)g_child_count,
                      max_running_tasks);
            continue;
        }

        struct Task task;
        int has_task = 0;

        log_debug("task_requesting", "Requesting task from runtime...");

        conn.event_immediate=service.stream_slots && service.active>0;
        if (!worker_request_task(&conn, &worker, &task, &has_task))
        {
            worker_disconnect(&conn);
            log_warn("task_request_failed", "Task request failed.");
            continue;
        }

        if (!has_task)
        {
            stream_empty=1;
            log_debug("no_task", "No task available.");
            continue;
        }

        stream_empty=0;
        if (idr_auto_command(task.command) || !idr_worker_task_compatible(&worker, &task)) {
            log_error("incompatible_task", "Refusing incompatible assignment %d.", task.id);
            worker_disconnect(&conn);
            continue; /* No ACCEPT or execution; coordinator reaps. */
        }

        log_info("task_received",
                 "Task received: id=%d command=%s argc=%d epoch=%d",
                 task.id,
                 task.command,
                 task.argument_count,
                 task.epoch);

        if (!worker_accept_task(&conn,
                                &worker,
                                task.id,
                                task.epoch))
        {
            worker_disconnect(&conn);
            log_warn("task_accept_failed",
                     "Could not accept task %d; discarding.",
                     task.id);
            continue;
        }

        if (persistent) {
            if (idr_persistent_begin(&service,&worker,&task)) {
                g_child_count=service.active;
            } else {
                task.state=TASK_FAILED;
                task.exit_status=-1;
                task.pid=-1;
                idr_persistent_stop(&service);
                if (!(event_dispatch?worker_send_result(&conn,&worker,&task):
                      report_persistent_result(&worker,&task,conn.fd,service.fd))) return 1;
            }
            continue;
        }

        if (event_dispatch) {
            if (!run_event_task(&conn,&worker,&task)) {
                worker_disconnect(&conn);
                log_error("event_oneshot_result_failed","Task completion or lease state uncertain; stopping.");
                return 1;
            }
            IDR_COVERAGE_CHECKPOINT();
            continue;
        }

        /*
         * Count the child before fork() so a very short-lived
         * child cannot exit and be reaped before the parent has
         * counted it. The handler decrements the same counter.
         */
        g_child_count++;

        pid_t child = fork();

        if (child < 0)
        {
            log_error("fork_failed", "fork: %s", strerror(errno));
            g_child_count--;
            continue;
        }

        if (child == 0)
        {
            run_task_in_child(&worker, &task);
        }
        IDR_COVERAGE_CHECKPOINT();
    }

    return 0;
}
