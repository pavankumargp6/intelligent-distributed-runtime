#include "workload.h"
#include "workload_service.h"
#include "../../src/gpu_memory.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int number(const char *s,unsigned min,unsigned max,unsigned *v)
{
    if (!s || *s<'0' || *s>'9') return 0;
    char *end;
    errno=0;
    unsigned long x=strtoul(s,&end,10);
    if (errno || *end || x<min || x>max) return 0;
    *v=(unsigned)x;
    return 1;
}

static void json_string(const char *s)
{
    putchar('"');
    for (;*s;s++) {
        unsigned char c=(unsigned char)*s;
        if (c=='"' || c=='\\') printf("\\%c",c);
        else if (c<32) printf("\\u%04x",(unsigned)c);
        else putchar(c);
    }
    putchar('"');
}

static void probe_json(const struct IdrCudaInfo *info)
{
    printf("{\"backend\":\"cuda\",\"mode\":\"native\",\"device\":%d,\"name\":",info->device);
    json_string(info->name);
    printf(",\"memory_bytes\":%" PRIu64 ",\"compute_capability\":\"%d.%d\",\"driver_version\":%d,\"runtime_version\":%d}\n",
           info->memory_bytes,info->major,info->minor,info->driver_version,info->runtime_version);
}

int main(int argc,char **argv)
{
    /* Each JSON record is flushed as a complete line, including when
     * multiple processes share a worker log. */
    setvbuf(stdout,NULL,_IOLBF,0);
    if (argc==2 && !strcmp(argv[1],"--serve-v1")) return idr_workload_serve();
    if (argc==2 && !strcmp(argv[1],"--serve-stream-v1")) return idr_workload_serve_stream();
    static const char *names[]={"vadd","reduce","matmul"};
    unsigned size,seed,warmups,repeats,device=0;
    char err[256]={0};
    struct IdrCudaInfo info={0};
    if (argc>=2 && !strcmp(argv[1],"--memory-probe")) {
        uint64_t limit=0,total=0,free_bytes=0,budget=0;
        if (argc!=4 || strcmp(argv[2],"cuda") || !number(argv[3],0,65535,&device) ||
            !idr_gpu_u64(getenv(IDR_GPU_MEMORY_ENV),&limit) || !limit) return 2;
        if (!idr_cuda_memory_info((int)device,&total,&free_bytes,err,sizeof err) ||
            !idr_gpu_effective_budget(limit,total,free_bytes,&budget)) {
            fprintf(stderr,"GPU memory probe failed: %s\n",err); return 3;
        }
        printf("CUDA_MEM_V1|%" PRIu64 "|%" PRIu64 "|%" PRIu64 "\n",total,free_bytes,budget);
        return 0;
    }
    if (argc>=2 && !strcmp(argv[1],"--probe")) {
        if ((argc!=3 && argc!=4) || (argc==4 && !number(argv[3],0,65535,&device))) return 2;
        if (!strcmp(argv[2],"cpu") && argc==3) {
            puts("{\"backend\":\"cpu\",\"mode\":\"native\",\"threads\":1}");
            return 0;
        }
        if (strcmp(argv[2],"cuda")) return 2;
        if (!idr_cuda_probe((int)device,&info,err,sizeof err)) {
            fprintf(stderr,"CUDA unavailable: %s\n",err);
            return 3;
        }
        probe_json(&info);
        return 0;
    }
    if (argc<7 || argc>8 || (strcmp(argv[1],"cpu") && strcmp(argv[1],"cuda"))) goto usage;
    int cuda=!strcmp(argv[1],"cuda");
    unsigned k;
    for (k=0;k<3;k++) if (!strcmp(argv[2],names[k])) break;
    if (k==3 || !number(argv[3],1,k==IDR_MATMUL?512:4194304,&size) ||
        !number(argv[4],1,UINT32_MAX,&seed) || !number(argv[5],0,100,&warmups) ||
        !number(argv[6],1,1000,&repeats) ||
        (argc==8 && (!cuda || !number(argv[7],0,65535,&device)))) goto usage;

    struct IdrWorkload job={0};
    if (!idr_workload_create(&job,(enum IdrWorkloadKind)k,size,seed)) {
        fprintf(stderr,"invalid workload or host allocation failed\n"); return 4;
    }
    idr_workload_reference(&job);
    void *ctx=NULL;
    uint64_t setup=0;
    int code=0;
    if (cuda) {
        uint64_t start=idr_workload_now_ns();
        if (!idr_cuda_open(&job,(int)device,&ctx,err,sizeof err)) {
            fprintf(stderr,"CUDA unavailable or setup failed: %s\n",err); code=3; goto done;
        }
        setup=idr_workload_now_ns()-start;
    }
    for (unsigned i=0;i<warmups+repeats;i++) {
        struct IdrWorkloadTiming t={0};
        if (cuda) {
            if (!idr_cuda_run(ctx,&job,&t,err,sizeof err)) {
                fprintf(stderr,"CUDA execution failed: %s\n",err); code=4; goto done;
            }
        } else {
            uint64_t start=idr_workload_now_ns();
            idr_workload_cpu(&job);
            t.compute_ns=t.total_ns=idr_workload_now_ns()-start;
        }
        if (!idr_workload_verify(&job)) {
            fprintf(stderr,"output verification failed at iteration %u\n",i); code=5; goto done;
        }
        if (i<warmups) continue;
        uint64_t digest=idr_workload_digest(&job);
        size_t input_bytes=job.inputs*sizeof(uint32_t)*(job.b?2:1);
        uint64_t payload=0;
        if (cuda && !idr_gpu_payload_bytes(names[k],size,&payload)) { code=4; goto done; }
        printf("{\"contract\":1,\"mode\":\"native\",\"backend\":\"%s\",\"workload\":\"%s\","
               "\"size\":%u,\"seed\":%u,\"repeat\":%u,\"device\":%d,\"input_bytes\":%zu,\"output_bytes\":%zu,"
               "\"device_payload_bytes\":%" PRIu64 ",\"verified\":true,\"digest\":\"%016" PRIx64 "\",\"setup_ns\":%" PRIu64 ",\"h2d_ns\":%" PRIu64
               ",\"compute_ns\":%" PRIu64 ",\"d2h_ns\":%" PRIu64 ",\"total_ns\":%" PRIu64 "}\n",
               argv[1],names[k],size,seed,i-warmups,cuda?(int)device:-1,input_bytes,job.output_bytes,
               payload,digest,setup,t.h2d_ns,t.compute_ns,t.d2h_ns,t.total_ns);
    }
    if (fflush(stdout)!=0 || ferror(stdout)) code=4;
done:
    idr_cuda_close(ctx);
    idr_workload_destroy(&job);
    return code;
usage:
    fprintf(stderr,"usage: %s cpu|cuda vadd|reduce|matmul size seed warmups repeats [cuda_device]\n"
                   "       %s --probe cpu|cuda [cuda_device]\n",argv[0],argv[0]);
    return 2;
}
