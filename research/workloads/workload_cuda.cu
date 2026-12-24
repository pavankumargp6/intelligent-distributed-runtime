/* Optional native CUDA execution. No simulated results and no CPU fallback.
 * Build with nvcc, then test on real hardware before reporting GPU results. */
#include "workload.h"
#include "../../src/gpu_memory.h"
#include <cstdlib>
#include <cuda_runtime.h>
#include <cstdio>
#include <cstring>
#include <new>

namespace {
constexpr unsigned BLOCK=IDR_GPU_REDUCE_BLOCK, TILE=16, MAX_BLOCKS=IDR_GPU_REDUCE_MAX_BLOCKS;

struct Context {
    uint32_t *a=nullptr, *b=nullptr;
    void *out=nullptr;
    uint64_t *partial=nullptr;
    cudaEvent_t start=nullptr, end=nullptr;
    enum IdrWorkloadKind kind=IDR_VADD;
    unsigned size=0, blocks=0;
    int device=0;
};

int fail(cudaError_t e,const char *step,char *err,size_t cap)
{
    if (e==cudaSuccess) return 0;
    if (err && cap) std::snprintf(err,cap,"%s: %s",step,cudaGetErrorString(e));
    return 1;
}

__global__ void vadd(const uint32_t *a,const uint32_t *b,uint32_t *out,size_t n)
{
    size_t idx=static_cast<size_t>(blockIdx.x)*blockDim.x+threadIdx.x;
    size_t stride=static_cast<size_t>(gridDim.x)*blockDim.x;
    for (;idx<n;idx+=stride) out[idx]=a[idx]+b[idx];
}

template <typename T>
__global__ void sum_blocks(const T *input,uint64_t *output,size_t n)
{
    __shared__ uint64_t scratch[BLOCK];
    size_t idx=static_cast<size_t>(blockIdx.x)*blockDim.x+threadIdx.x;
    size_t stride=static_cast<size_t>(gridDim.x)*blockDim.x;
    uint64_t value=0;
    for (;idx<n;idx+=stride) value+=input[idx];
    scratch[threadIdx.x]=value;
    __syncthreads();
    for (unsigned offset=BLOCK/2;offset;offset/=2) {
        if (threadIdx.x<offset) scratch[threadIdx.x]+=scratch[threadIdx.x+offset];
        __syncthreads();
    }
    if (!threadIdx.x) output[blockIdx.x]=scratch[0];
}

__global__ void matmul(const uint32_t *a,const uint32_t *b,uint32_t *out,unsigned n)
{
    __shared__ uint32_t lhs[TILE][TILE], rhs[TILE][TILE];
    unsigned row=blockIdx.y*TILE+threadIdx.y, col=blockIdx.x*TILE+threadIdx.x;
    uint32_t sum=0;
    for (unsigned base=0;base<n;base+=TILE) {
        unsigned ac=base+threadIdx.x, br=base+threadIdx.y;
        lhs[threadIdx.y][threadIdx.x]=(row<n && ac<n)?a[row*n+ac]:0;
        rhs[threadIdx.y][threadIdx.x]=(br<n && col<n)?b[br*n+col]:0;
        __syncthreads();
        for (unsigned k=0;k<TILE;k++) sum+=lhs[threadIdx.y][k]*rhs[k][threadIdx.x];
        __syncthreads();
    }
    if (row<n && col<n) out[row*n+col]=sum;
}

void release(Context *c)
{
    if (!c) return;
    if (c->start) (void)cudaEventDestroy(c->start);
    if (c->end) (void)cudaEventDestroy(c->end);
    if (c->a) (void)cudaFree(c->a);
    if (c->b) (void)cudaFree(c->b);
    if (c->out) (void)cudaFree(c->out);
    if (c->partial) (void)cudaFree(c->partial);
    delete c;
}
}

extern "C" int idr_cuda_probe(int device,struct IdrCudaInfo *info,char *err,size_t cap)
{
    int count=0;
    if (fail(cudaGetDeviceCount(&count),"cudaGetDeviceCount",err,cap)) return 0;
    if (device<0 || device>=count || !info) {
        if (err && cap) std::snprintf(err,cap,"device %d unavailable (device count %d)",device,count);
        return 0;
    }
    cudaDeviceProp p{};
    IdrCudaInfo result{};
    if (fail(cudaGetDeviceProperties(&p,device),"cudaGetDeviceProperties",err,cap) ||
        fail(cudaDriverGetVersion(&result.driver_version),"cudaDriverGetVersion",err,cap) ||
        fail(cudaRuntimeGetVersion(&result.runtime_version),"cudaRuntimeGetVersion",err,cap)) return 0;
    std::snprintf(result.name,sizeof result.name,"%s",p.name);
    result.device=device;
    result.memory_bytes=p.totalGlobalMem;
    result.major=p.major;
    result.minor=p.minor;
    *info=result;
    return 1;
}

extern "C" int idr_cuda_memory_info(int device,uint64_t *total,uint64_t *free_bytes,char *err,size_t cap)
{
    IdrCudaInfo info{};
    size_t t=0,f=0;
    if (!total || !free_bytes || !idr_cuda_probe(device,&info,err,cap) ||
        fail(cudaSetDevice(device),"cudaSetDevice",err,cap) ||
        fail(cudaFree(nullptr),"CUDA context initialization",err,cap) ||
        fail(cudaMemGetInfo(&f,&t),"cudaMemGetInfo",err,cap)) return 0;
    *total=t; *free_bytes=f;
    return 1;
}

extern "C" int idr_cuda_open(const struct IdrWorkload *j,int device,void **context,char *err,size_t cap)
{
    if (!j || !context) return 0;
    uint64_t total=0,free_bytes=0,requested=UINT64_MAX,budget=0,payload=0;
    const char *env=std::getenv(IDR_GPU_MEMORY_ENV);
    const char *kind=j->kind==IDR_VADD?"vadd":j->kind==IDR_REDUCE?"reduce":j->kind==IDR_MATMUL?"matmul":"invalid";
    if (env && (!idr_gpu_u64(env,&requested) || !requested)) {
        if (err && cap) std::snprintf(err,cap,"invalid GPU memory budget");
        return 0;
    }
    if (!idr_cuda_memory_info(device,&total,&free_bytes,err,cap)) return 0;
    if (!idr_gpu_payload_bytes(kind,j->size,&payload) ||
        !idr_gpu_effective_budget(requested,total,free_bytes,&budget) || payload>budget) {
        if (err && cap) std::snprintf(err,cap,"GPU memory admission rejected");
        return 0;
    }
    Context *c=new(std::nothrow) Context;
    if (!c) {
        if (err && cap) std::snprintf(err,cap,"host context allocation failed");
        return 0;
    }
    c->kind=j->kind;
    c->size=j->size;
    c->device=device;
    unsigned blocks=static_cast<unsigned>((j->inputs+BLOCK-1)/BLOCK);
    c->blocks=blocks<MAX_BLOCKS?blocks:MAX_BLOCKS;
    size_t bytes=j->inputs*sizeof(uint32_t);
    if (fail(cudaMalloc(reinterpret_cast<void **>(&c->a),bytes),"allocate input A",err,cap) ||
        (j->b && fail(cudaMalloc(reinterpret_cast<void **>(&c->b),bytes),"allocate input B",err,cap)) ||
        fail(cudaMalloc(&c->out,j->output_bytes),"allocate output",err,cap) ||
        (j->kind==IDR_REDUCE && fail(cudaMalloc(reinterpret_cast<void **>(&c->partial),
                           c->blocks*sizeof(uint64_t)),"allocate reduction scratch",err,cap)) ||
        fail(cudaEventCreate(&c->start),"create start event",err,cap) ||
        fail(cudaEventCreate(&c->end),"create end event",err,cap)) {
        release(c);
        return 0;
    }
    *context=c;
    return 1;
}

extern "C" int idr_cuda_run(void *context,struct IdrWorkload *j,struct IdrWorkloadTiming *timing,
                           char *err,size_t cap)
{
    Context *c=static_cast<Context *>(context);
    if (!c || !j || !timing || c->kind!=j->kind || c->size!=j->size) {
        if (err && cap) std::snprintf(err,cap,"invalid context or workload shape");
        return 0;
    }
    uint64_t begin=idr_workload_now_ns();
    size_t bytes=j->inputs*sizeof(uint32_t);
    if (fail(cudaMemcpy(c->a,j->a,bytes,cudaMemcpyHostToDevice),"H2D A",err,cap) ||
        (j->b && fail(cudaMemcpy(c->b,j->b,bytes,cudaMemcpyHostToDevice),"H2D B",err,cap))) return 0;
    /* Pageable memory copies can stage asynchronously; include completion in
     * the host-measured transfer interval, with no overlap between phases. */
    if (fail(cudaDeviceSynchronize(),"H2D completion",err,cap)) return 0;
    uint64_t copied=idr_workload_now_ns();
    if (fail(cudaEventRecord(c->start),"record start event",err,cap)) return 0;
    if (j->kind==IDR_VADD) {
        vadd<<<c->blocks,BLOCK>>>(c->a,c->b,static_cast<uint32_t *>(c->out),j->inputs);
    } else if (j->kind==IDR_REDUCE) {
        sum_blocks<uint32_t><<<c->blocks,BLOCK>>>(c->a,c->partial,j->inputs);
        if (fail(cudaGetLastError(),"first reduction launch",err,cap)) return 0;
        sum_blocks<uint64_t><<<1,BLOCK>>>(c->partial,static_cast<uint64_t *>(c->out),c->blocks);
    } else {
        dim3 block(TILE,TILE),grid((j->size+TILE-1)/TILE,(j->size+TILE-1)/TILE);
        matmul<<<grid,block>>>(c->a,c->b,static_cast<uint32_t *>(c->out),j->size);
    }
    if (fail(cudaGetLastError(),"kernel launch",err,cap) ||
        fail(cudaEventRecord(c->end),"record end event",err,cap) ||
        fail(cudaEventSynchronize(c->end),"kernel completion",err,cap)) return 0;
    float ms=0;
    if (fail(cudaEventElapsedTime(&ms,c->start,c->end),"kernel elapsed time",err,cap) || !(ms>=0)) return 0;
    uint64_t download=idr_workload_now_ns();
    if (fail(cudaMemcpy(j->out,c->out,j->output_bytes,cudaMemcpyDeviceToHost),"D2H output",err,cap) ||
        fail(cudaDeviceSynchronize(),"D2H completion",err,cap)) return 0;
    uint64_t end=idr_workload_now_ns();
    *timing=IdrWorkloadTiming{copied-begin,static_cast<uint64_t>(ms*1000000.0+0.5),end-download,end-begin};
    return 1;
}

extern "C" void idr_cuda_close(void *context)
{
    release(static_cast<Context *>(context));
}
