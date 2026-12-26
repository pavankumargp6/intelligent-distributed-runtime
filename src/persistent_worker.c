#define _GNU_SOURCE
#include "persistent_worker.h"
#include "persistent_protocol.h"
#include "workload_routing.h"
#include "log.h"
#include <inttypes.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)) return 0;
    return (uint64_t)t.tv_sec*1000000000ULL+(uint64_t)t.tv_nsec;
}

void idr_persistent_stop(struct PersistentWorker *p)
{
    if (p->stream_slots && p->pid>0) {
        uint64_t n=now_ns();
        for (int i=0;i<p->stream_slots;i++) if (p->stream[i].occupied)
            p->stream[i].timed_out=p->stream[i].deadline_ns && (!n || n>=p->stream[i].deadline_ns);
    }
    if (p->fd>=0) close(p->fd);
    p->fd=-1;
    if (p->pid>0) {
        /* Child is not reaped anywhere else, so the PID cannot be recycled. */
        (void)kill(p->pid,SIGKILL);
        while (waitpid(p->pid,NULL,0)<0 && errno==EINTR) {}
    }
    p->pid=-1;
}

int idr_persistent_start(struct PersistentWorker *p,const char *path,int inherited_fd,
                         uint64_t configured,uint64_t *budget)
{
    if (p->pid>0 || p->active || !idr_cuda_path_valid(path) || !configured ||
        access(path,X_OK)!=0) return 0;
    int fd[2];
    if (socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,fd)) return 0;
    pid_t parent=getpid(), child=fork();
    if (child==0) {
        close(fd[0]);
        if (inherited_fd>=0) close(inherited_fd);
        if (prctl(PR_SET_PDEATHSIG,SIGKILL) || getppid()!=parent ||
            dup2(fd[1],STDIN_FILENO)<0) _exit(127);
        if (fd[1]!=STDIN_FILENO) close(fd[1]);
        else if (fcntl(STDIN_FILENO,F_SETFD,0)<0) _exit(127);
        execl(path,path,p->stream_slots?"--serve-stream-v1":"--serve-v1",(char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    if (child<0) { close(fd[0]); return 0; }
    p->pid=child; p->fd=fd[0];
    struct pollfd ready={.fd=p->fd,.events=POLLIN};
    char b[IDR_PERSISTENT_PACKET],*f[3];
    uint64_t reported,slots=0;
    /* A startup failure must not lead to an advertised CUDA capability. */
    if (poll(&ready,1,10000)<=0 || idr_packet_recv(p->fd,b,1)<=0 ||
        !idr_packet_fields(b,f,p->stream_slots?3:2) ||
        strcmp(f[0],p->stream_slots?"READY_STREAM_V1":"READY_V1") ||
        !idr_gpu_u64(f[1],&reported) || !reported || reported>configured ||
        (p->stream_slots && (!idr_gpu_u64(f[2],&slots) || slots!=(uint64_t)p->stream_slots || reported%8))) {
        idr_persistent_stop(p);
        return 0;
    }
    *budget=reported; p->budget=reported;
    log_info("persistent_cuda_ready","pid=%d budget_bytes=%" PRIu64,(int)p->pid,reported);
    return 1;
}

static int stream_begin(struct PersistentWorker *p,const struct Worker *w,const struct Task *task)
{
    uint64_t now=now_ns(),bytes,occupied=0;
    int slot=-1;
    if (p->active>=p->stream_slots || p->pid<=0 || !now || task->id<=0 || task->epoch<=0 ||
        task->timeout_seconds<0 || !idr_cuda_command(task->command) ||
        !idr_worker_task_compatible(w,task) || !idr_gpu_reservation_bytes(w,task,&bytes)) return 0;
    for (int i=0;i<p->stream_slots;i++) {
        if (p->stream[i].occupied) {
            if (p->stream[i].task.id==task->id) return 0;
            occupied+=p->stream[i].bytes;
        } else if (slot<0) slot=i;
    }
    if (slot<0 || occupied>p->budget || bytes>p->budget-occupied ||
        occupied>w->gpu_memory_budget_bytes || bytes>w->gpu_memory_budget_bytes-occupied) return 0;
    char b[IDR_PERSISTENT_PACKET];
    int n=snprintf(b,sizeof b,"RUN_STREAM_V1|%d|%d|%d|%s|%s|%s|%s|%s",slot,task->id,task->epoch,
                   task->arguments[1],task->arguments[2],task->arguments[3],task->arguments[4],task->arguments[5]);
    if (n<0 || (size_t)n>=sizeof b || !idr_packet_send(p->fd,b)) return 0;
    p->stream[slot].task=*task;
    p->stream[slot].bytes=bytes;
    p->stream[slot].deadline_ns=task->timeout_seconds?now+(uint64_t)task->timeout_seconds*1000000000ULL:0;
    p->stream[slot].occupied=1; p->stream[slot].timed_out=0; p->active++;
    log_info("stream_dispatch","task_id=%d epoch=%d pid=%d slot=%d active=%d reserved_bytes=%llu",
             task->id,task->epoch,(int)p->pid,slot,p->active,(unsigned long long)(occupied+bytes));
    return 1;
}

static int stream_poll(struct PersistentWorker *p,struct Task *result)
{
    if (p->pid>0) {
        uint64_t now=now_ns(),slot,id,epoch,code;
        char b[IDR_PERSISTENT_PACKET],*f[5];
        int n=idr_packet_recv(p->fd,b,1),expired=0;
        for (int i=0;i<p->stream_slots;i++) if (p->stream[i].occupied &&
            p->stream[i].deadline_ns && (!now || now>=p->stream[i].deadline_ns)) expired=1;
        if (!expired && n==-2) return 0;
        if (!expired && n>0 && idr_packet_fields(b,f,5) && !strcmp(f[0],"DONE_STREAM_V1") &&
            idr_gpu_u64(f[1],&slot) && slot<(uint64_t)p->stream_slots && p->stream[slot].occupied &&
            idr_gpu_u64(f[2],&id) && id==(uint64_t)p->stream[slot].task.id &&
            idr_gpu_u64(f[3],&epoch) && epoch==(uint64_t)p->stream[slot].task.epoch &&
            idr_gpu_u64(f[4],&code) && code==0) {
            *result=p->stream[slot].task;
            result->pid=-1; result->state=TASK_COMPLETED; result->exit_status=0;
            p->stream[slot].occupied=0; p->stream[slot].bytes=0; p->active--;
            return 1;
        }
        log_warn("stream_reset","pid=%d active=%d reason=%s",(int)p->pid,p->active,
                 expired?"deadline":"protocol_or_exit");
        idr_persistent_stop(p); // a single GPU context: quarantine all active tasks
    }
    // No restart until every affected lease has a terminal result.
    for (int i=0;i<p->stream_slots;i++) if (p->stream[i].occupied) {
        *result=p->stream[i].task; result->pid=-1; result->exit_status=-1;
        result->state=p->stream[i].timed_out?TASK_TIMED_OUT:TASK_FAILED;
        p->stream[i].occupied=0; p->stream[i].bytes=0; p->active--;
        return 1;
    }
    return 0;
}

int idr_persistent_begin(struct PersistentWorker *p,const struct Worker *w,const struct Task *task)
{
    if (p->stream_slots) return stream_begin(p,w,task);
    uint64_t now=now_ns();
    if (p->active || p->pid<=0 || !now || task->id<=0 || task->epoch<=0 ||
        task->timeout_seconds<0 || !idr_cuda_command(task->command) ||
        !idr_worker_task_compatible(w,task)) return 0;
    char b[IDR_PERSISTENT_PACKET];
    int n=snprintf(b,sizeof b,"RUN_V1|%d|%d|%s|%s|%s|%s|%s",task->id,task->epoch,
                   task->arguments[1],task->arguments[2],task->arguments[3],
                   task->arguments[4],task->arguments[5]);
    if (n<0 || (size_t)n>=sizeof b || !idr_packet_send(p->fd,b)) {
        idr_persistent_stop(p);
        return 0;
    }
    p->task=*task; p->active=1;
    p->deadline_ns=task->timeout_seconds?now+(uint64_t)task->timeout_seconds*1000000000ULL:0;
    log_info("persistent_cuda_dispatch","task_id=%d epoch=%d pid=%d",task->id,task->epoch,(int)p->pid);
    return 1;
}

/* Wait for the service without blocking the normal heartbeat cadence.
 * A monotonic deadline shortens the wait, including when the daemon stalls. */
double idr_persistent_wait(struct PersistentWorker *p,double interval)
{
    if (!p->active || p->fd<0 || interval<=0) return 0;
    uint64_t start=now_ns(),end;
    if (!start) return 0;
    double seconds=interval>1.0?1.0:interval;
    if (p->stream_slots) for (int i=0;i<p->stream_slots;i++) {
        uint64_t deadline=p->stream[i].deadline_ns;
        if (!p->stream[i].occupied || !deadline) continue;
        if (start>=deadline) return 0;
        double remain=(double)(deadline-start)/1e9;
        if (remain<seconds) seconds=remain;
    }
    if (!p->stream_slots && p->deadline_ns) {
        if (start>=p->deadline_ns) return 0;
        double remaining=(double)(p->deadline_ns-start)/1e9;
        if (remaining<seconds) seconds=remaining;
    }
    struct pollfd ready={.fd=p->fd,.events=POLLIN};
    (void)poll(&ready,1,(int)(seconds*1000.0+0.999));
    end=now_ns();
    return end>=start?(double)(end-start)/1e9:0;
}

int idr_persistent_poll(struct PersistentWorker *p,struct Task *result)
{
    if (p->stream_slots) return stream_poll(p,result);
    if (p->pid<=0) return 0;
    char b[IDR_PERSISTENT_PACKET],*f[4];
    int n=idr_packet_recv(p->fd,b,1);
    if (!p->active) {
        if (n!=-2) idr_persistent_stop(p);
        return 0;
    }
    uint64_t now=now_ns(),id,epoch,code;
    int timed_out=p->deadline_ns && (!now || now>=p->deadline_ns);
    if (n==-2 && !timed_out) return 0;
    *result=p->task;
    result->pid=-1;
    /* Deadline is checked before accepting a packet: late completion is
     * conservatively timed out, even if it was already buffered. */
    if (!timed_out && n>0 && idr_packet_fields(b,f,4) && !strcmp(f[0],"DONE_V1") &&
        idr_gpu_u64(f[1],&id) && id==(uint64_t)result->id &&
        idr_gpu_u64(f[2],&epoch) && epoch==(uint64_t)result->epoch &&
        idr_gpu_u64(f[3],&code) && code<=5) {
        result->state=code?TASK_FAILED:TASK_COMPLETED;
        result->exit_status=(int)code;
        if (code) idr_persistent_stop(p); /* quarantine any failed context */
    } else {
        log_warn("persistent_cuda_reset","task_id=%d epoch=%d pid=%d reason=%s",
                 result->id,result->epoch,(int)p->pid,timed_out?"timeout":"protocol_or_exit");
        idr_persistent_stop(p);
        result->state=timed_out?TASK_TIMED_OUT:TASK_FAILED;
        result->exit_status=-1;
    }
    p->active=0;
    return 1;
}
