#include "workload.h"
#include <stdio.h>

static int unavailable(char *err,size_t cap)
{
    if (err && cap) snprintf(err,cap,"CUDA backend not built; use make workloads-cuda on a CUDA-equipped host");
    return 0;
}
int idr_cuda_probe(int device,struct IdrCudaInfo *info,char *err,size_t cap)
{ (void)device; (void)info; return unavailable(err,cap); }
int idr_cuda_memory_info(int device,uint64_t *total,uint64_t *free_bytes,char *err,size_t cap)
{ (void)device; (void)total; (void)free_bytes; return unavailable(err,cap); }
int idr_cuda_open(const struct IdrWorkload *j,int device,void **context,char *err,size_t cap)
{ (void)j; (void)device; (void)context; return unavailable(err,cap); }
int idr_cuda_run(void *context,struct IdrWorkload *j,struct IdrWorkloadTiming *t,char *err,size_t cap)
{ (void)context; (void)j; (void)t; return unavailable(err,cap); }
void idr_cuda_close(void *context) { (void)context; }

int idr_workload_serve_stream(void) { return 3; }
