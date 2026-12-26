#ifndef IDR_WORKLOAD_ROUTING_H
#define IDR_WORKLOAD_ROUTING_H

#include <string.h>
#include <stdint.h>
#include "worker.h"
#include "gpu_memory.h"

static inline int idr_named_command(const char *command, const char *name)
{
    const char *base = strrchr(command, '/');
    return strcmp(base ? base + 1 : command, name) == 0;
}
static inline int idr_cuda_command(const char *cmd) { return idr_named_command(cmd, "idr-workload-cuda"); }
static inline int idr_auto_command(const char *cmd) { return idr_named_command(cmd, "idr-workload-auto"); }
static inline int idr_cpu_command(const char *cmd) { return idr_named_command(cmd, "idr-workload"); }

static inline int idr_named_path_valid(const char *path, const char *name)
{
    if (!path || path[0] != '/' || strlen(path) >= TASK_COMMAND_SIZE ||
        !idr_named_command(path, name)) return 0;
    for (const char *p = path; *p; ++p)
        if ((unsigned char)*p < 33 || (unsigned char)*p > 126 ||
            *p == '|' || *p == ',') return 0;
    return 1;
}

static inline int idr_cuda_path_valid(const char *path)
{
    return idr_named_path_valid(path, "idr-workload-cuda");
}
static inline int idr_cpu_path_valid(const char *path)
{
    return idr_named_path_valid(path, "idr-workload");
}
static inline int idr_dedicated_worker(const struct Worker *w)
{
    return w->cuda_workload_path[0] || w->cpu_workload_path[0];
}
static inline int idr_dedicated_capacity(const struct Worker *w)
{ return w->cuda_stream_slots ? w->cuda_stream_slots : 1; }
static inline const char *idr_registration_ack(const struct Worker *w)
{
    return w->cuda_stream_slots ? "REGISTER_ACK|CUDA_STREAM_V1" :
           w->cuda_workload_path[0] ? (w->gpu_memory_budget_bytes ? "REGISTER_ACK|CUDA_MEM_V1" : "REGISTER_ACK|CUDA_V1") :
           w->cpu_workload_path[0] ? "REGISTER_ACK|CPU_V1" : "REGISTER_ACK";
}

static inline int idr_positive_decimal(const char *s, uint64_t min, uint64_t max)
{
    uint64_t n = 0;
    if (!*s) return 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return 0;
        unsigned d = (unsigned)(*s - '0');
        if (n > (UINT64_MAX - d) / 10) return 0;
        n = n * 10 + d;
        if (n > max) return 0;
    }
    return n >= min;
}
static inline int idr_workload_kind_valid(const char *kind)
{
    return !strcmp(kind,"vadd") || !strcmp(kind,"reduce") || !strcmp(kind,"matmul");
}
static inline int idr_workload_args_valid(const struct Task *t, const char *backend, int cuda)
{
    const char *kind=t->arguments[1];
    return t->argument_count == (cuda ? 7 : 6) &&
           !strcmp(t->arguments[0],backend) &&
           (!cuda || !strcmp(t->arguments[6],"0")) && idr_workload_kind_valid(kind) &&
           idr_positive_decimal(t->arguments[2],1,!strcmp(kind,"matmul") ? 512 : 4194304) &&
           idr_positive_decimal(t->arguments[3],1,UINT32_MAX) &&
           idr_positive_decimal(t->arguments[4],0,100) &&
           idr_positive_decimal(t->arguments[5],1,1000);
}
static inline int idr_cuda_task_valid(const struct Task *t)
{
    return !idr_cuda_command(t->command) ||
           (idr_cuda_path_valid(t->command) && idr_workload_args_valid(t,"cuda",1));
}
static inline int idr_auto_task_valid(const struct Task *t)
{
    return idr_named_path_valid(t->command,"idr-workload-auto") && idr_workload_args_valid(t,"auto",0);
}

/* Replace only the reserved basename in a COPY of the durable task. The
 * client must allow both exact sibling executable paths at submission. */
static inline int idr_auto_resolve(const struct Task *t, int cuda, struct Task *out)
{
    if (!idr_auto_task_valid(t)) return 0;
    *out=*t;
    char *base=strrchr(out->command,'/')+1;
    strcpy(base,cuda?"idr-workload-cuda":"idr-workload");
    strcpy(out->arguments[0],cuda?"cuda":"cpu");
    if (cuda) { strcpy(out->arguments[6],"0"); out->argument_count=7; }
    return 1;
}
static inline int idr_gpu_task_bytes(const struct Task *t,uint64_t *bytes)
{
    uint64_t size;
    if (!(idr_auto_command(t->command)?idr_auto_task_valid(t):
          idr_cuda_command(t->command)&&idr_cuda_task_valid(t))) return 0;
    return idr_gpu_u64(t->arguments[2],&size) && idr_gpu_payload_bytes(t->arguments[1],size,bytes);
}
static inline int idr_gpu_reservation_bytes(const struct Worker *w,const struct Task *t,uint64_t *bytes)
{
    if (!idr_gpu_task_bytes(t,bytes)) return 0;
    if (w->cuda_stream_slots) *bytes=idr_stream_aligned_bytes(*bytes);
    return 1;
}
static inline int idr_gpu_budget_fits(const struct Worker *w,const struct Task *t)
{
    uint64_t bytes;
    return !w->gpu_memory_budget_bytes ||
           (w->cuda_workload_path[0] && idr_gpu_reservation_bytes(w,t,&bytes) && bytes<=w->gpu_memory_budget_bytes);
}
static inline int idr_worker_task_compatible(const struct Worker *w, const struct Task *t)
{
    if (!idr_gpu_budget_fits(w,t)) return 0;
    if (idr_auto_command(t->command)) {
        struct Task resolved;
        if (w->cuda_stream_slots || !idr_dedicated_worker(w) || !idr_auto_resolve(t,w->cuda_workload_path[0]!=0,&resolved)) return 0;
        const char *path=w->cuda_workload_path[0]?w->cuda_workload_path:w->cpu_workload_path;
        return !strcmp(path,resolved.command);
    }
    if (idr_cuda_command(t->command))
        return idr_cuda_task_valid(t) && w->cuda_workload_path[0] &&
               !strcmp(w->cuda_workload_path,t->command);
    if (w->cpu_workload_path[0])
        return !strcmp(w->cpu_workload_path,t->command) && idr_workload_args_valid(t,"cpu",0);
    return !w->cuda_workload_path[0];
}
#endif
