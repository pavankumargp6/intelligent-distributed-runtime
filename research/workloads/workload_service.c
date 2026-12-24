/* CUDA-only service for the worker's private socket. A single shape cache
 * owns at most one payload; inputs and verification references are fresh
 * for every request. No arbitrary command execution, fallback or replay. */
#include "workload.h"
#include "workload_service.h"
#include "../../src/gpu_memory.h"
#include "../../src/persistent_protocol.h"
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static int bounded(const char *text,uint64_t lo,uint64_t hi,uint64_t *out)
{
    return idr_gpu_u64(text,out) && *out>=lo && *out<=hi;
}

int idr_workload_serve(void)
{
    char b[IDR_PERSISTENT_PACKET],err[256]={0},*f[8];
    uint64_t requested,total,free_bytes,budget;
    int fd=STDIN_FILENO,type=0;
    socklen_t len=sizeof type;
    if (getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&len) || type!=SOCK_SEQPACKET ||
        !idr_gpu_u64(getenv(IDR_GPU_MEMORY_ENV),&requested) || !requested) return 2;
    uint64_t start=idr_workload_now_ns();
    if (!idr_cuda_memory_info(0,&total,&free_bytes,err,sizeof err) ||
        !idr_gpu_effective_budget(requested,total,free_bytes,&budget)) {
        fprintf(stderr,"persistent CUDA startup failed: %s\n",err);
        return 3;
    }
    printf("{\"persistent\":1,\"event\":\"ready\",\"pid\":%d,\"budget_bytes\":%" PRIu64
           ",\"startup_ns\":%" PRIu64 "}\n",(int)getpid(),budget,idr_workload_now_ns()-start);
    snprintf(b,sizeof b,"READY_V1|%" PRIu64,budget);
    if (fflush(stdout) || !idr_packet_send(fd,b)) return 4;
    static const char *names[]={"vadd","reduce","matmul"};
    void *ctx=NULL;
    unsigned cached_kind=0,cached_size=0;
    int outcome=0;
    for (;;) {
        int n=idr_packet_recv(fd,b,0);
        if (!n) break;
        if (n<0 || !idr_packet_fields(b,f,8) || strcmp(f[0],"RUN_V1")) { outcome=2; break; }
        uint64_t id,epoch,size,seed,warmups,repeats,payload;
        unsigned k;
        for (k=0;k<3;k++) if (!strcmp(f[3],names[k])) break;
        if (k==3 || !bounded(f[1],1,INT_MAX,&id) || !bounded(f[2],1,INT_MAX,&epoch) ||
            !bounded(f[4],1,k==IDR_MATMUL?512:4194304,&size) ||
            !bounded(f[5],1,UINT32_MAX,&seed) || !bounded(f[6],0,100,&warmups) ||
            !bounded(f[7],1,1000,&repeats) || !idr_gpu_payload_bytes(names[k],size,&payload)) {
            outcome=2; break;
        }
        start=idr_workload_now_ns();
        int code=0,hit=ctx && cached_kind==k && cached_size==(unsigned)size;
        struct IdrWorkload job={0};
        uint64_t setup=0;
        /* Retain the startup budget, and use the underlying fresh free
         * memory check before every cache miss. Never hold two allocations. */
        if (payload>budget) { code=3; goto done; }
        if (!idr_workload_create(&job,(enum IdrWorkloadKind)k,(unsigned)size,(uint32_t)seed)) {
            code=4; goto done;
        }
        idr_workload_reference(&job);
        if (!hit) {
            uint64_t begin=idr_workload_now_ns();
            idr_cuda_close(ctx); ctx=NULL;
            if (!idr_cuda_open(&job,0,&ctx,err,sizeof err)) { code=3; goto done; }
            cached_kind=k; cached_size=(unsigned)size;
            setup=idr_workload_now_ns()-begin;
        }
        for (uint64_t i=0;i<warmups+repeats;i++) {
            struct IdrWorkloadTiming t={0};
            if (!idr_cuda_run(ctx,&job,&t,err,sizeof err)) { code=4; break; }
            if (!idr_workload_verify(&job)) { code=5; break; }
            if (i<warmups) continue;
            printf("{\"contract\":1,\"mode\":\"native\",\"backend\":\"cuda\",\"persistent\":1,"
                   "\"task_id\":%" PRIu64 ",\"epoch\":%" PRIu64 ",\"pid\":%d,\"cache_hit\":%s,"
                   "\"workload\":\"%s\",\"size\":%" PRIu64 ",\"seed\":%" PRIu64 ",\"repeat\":%" PRIu64
                   ",\"device\":0,\"input_bytes\":%zu,\"output_bytes\":%zu,\"device_payload_bytes\":%" PRIu64
                   ",\"verified\":true,\"digest\":\"%016" PRIx64 "\",\"setup_ns\":%" PRIu64
                   ",\"h2d_ns\":%" PRIu64 ",\"compute_ns\":%" PRIu64 ",\"d2h_ns\":%" PRIu64 ",\"total_ns\":%" PRIu64 "}\n",
                   id,epoch,(int)getpid(),hit?"true":"false",names[k],size,seed,i-warmups,
                   job.inputs*sizeof(uint32_t)*(job.b?2:1),job.output_bytes,payload,
                   idr_workload_digest(&job),setup,t.h2d_ns,t.compute_ns,t.d2h_ns,t.total_ns);
        }
done:
        idr_workload_destroy(&job);
        if (code) fprintf(stderr,"persistent CUDA task error %d: %s\n",code,err);
        printf("{\"persistent\":1,\"event\":\"done\",\"task_id\":%" PRIu64 ",\"epoch\":%" PRIu64
               ",\"pid\":%d,\"code\":%d,\"wall_ns\":%" PRIu64 "}\n",
               id,epoch,(int)getpid(),code,idr_workload_now_ns()-start);
        snprintf(b,sizeof b,"DONE_V1|%" PRIu64 "|%" PRIu64 "|%d",id,epoch,code);
        if (fflush(stdout) || ferror(stdout) || !idr_packet_send(fd,b)) { outcome=4; break; }
        if (code) { outcome=code; break; }
    }
    idr_cuda_close(ctx);
    return outcome;
}
