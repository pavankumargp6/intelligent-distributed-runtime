/* Opt-in, process-local fixed-shape CUDA microbatch experiment.
 * Same kernels as workload_cuda.cu. No CPU fallback, no coordinator protocol. */
#include "workload.h"
#include "../../src/gpu_memory.h"
#include <cuda_runtime.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <inttypes.h>
#include <vector>
#include <new>

namespace {
#include "workload_kernels.cuh"

bool check(cudaError_t e,const char *where)
{
    if (e==cudaSuccess) return true;
    std::fprintf(stderr,"%s: %s\n",where,cudaGetErrorString(e)); return false;
}

struct Job {
    IdrWorkload w{};
    unsigned seed=0;
    uint64_t digest=0, event_ns[4]{};
    unsigned lane=0;
    uint64_t allocation_ns=0;
    ~Job() { idr_workload_destroy(&w); }
};
struct Slot {
    uint32_t *a=nullptr,*b=nullptr,*ha=nullptr,*hb=nullptr;
    void *out=nullptr,*hout=nullptr;
    uint64_t *partial=nullptr;
    cudaStream_t stream=nullptr;
    Job *active=nullptr;
    cudaEvent_t ev[4]{};
    Slot()=default;
    Slot(const Slot&)=delete;
    Slot& operator=(const Slot&)=delete;
    ~Slot() {
        if (stream) (void)cudaStreamSynchronize(stream);
        for (auto e:ev) if(e) (void)cudaEventDestroy(e);
        if (stream) (void)cudaStreamDestroy(stream);
        if(a) (void)cudaFree(a);
        if(b) (void)cudaFree(b);
        if(out) (void)cudaFree(out);
        if(partial) (void)cudaFree(partial);
        if(ha) (void)cudaFreeHost(ha);
        if(hb) (void)cudaFreeHost(hb);
        if(hout) (void)cudaFreeHost(hout);
    }
    bool open(const IdrWorkload &j,unsigned blocks) {
        const size_t bytes=j.inputs*sizeof(uint32_t);
        if (!check(cudaStreamCreateWithFlags(&stream,cudaStreamNonBlocking),"stream") ||
            !check(cudaMalloc((void **)&a,bytes),"device A") ||
            !check(cudaMallocHost((void **)&ha,bytes),"pinned A") ||
            (j.b && (!check(cudaMalloc((void **)&b,bytes),"device B") ||
                      !check(cudaMallocHost((void **)&hb,bytes),"pinned B"))) ||
            !check(cudaMalloc(&out,j.output_bytes),"device output") ||
            !check(cudaMallocHost(&hout,j.output_bytes),"pinned output") ||
            (j.kind==IDR_REDUCE && !check(cudaMalloc((void **)&partial,blocks*sizeof(uint64_t)),"device scratch")))
            return false;
        for (auto &e:ev) if (!check(cudaEventCreate(&e),"event")) return false;
        return true;
    }
    bool collect(cudaEvent_t origin) {
        if (!active) return true;
        if (!check(cudaStreamSynchronize(stream),"stream completion")) return false;
        for (unsigned i=0;i<4;i++) {
            float ms=0;
            if (!check(cudaEventElapsedTime(&ms,origin,ev[i]),"event elapsed") || !(ms>=0)) return false;
            active->event_ns[i]=(uint64_t)(ms*1000000.0+0.5);
        }
        std::memcpy(active->w.out,hout,active->w.output_bytes);
        active=nullptr;
        return true;
    }
    bool enqueue(Job &job,unsigned lane,unsigned blocks,cudaEvent_t origin) {
        if (active) return false;
        auto &j=job.w;
        const size_t bytes=j.inputs*sizeof(uint32_t);
        std::memcpy(ha,j.a,bytes);
        if(j.b) std::memcpy(hb,j.b,bytes);
        active=&job; job.lane=lane;
        if (!check(cudaStreamWaitEvent(stream,origin,0),"wait origin") ||
            !check(cudaEventRecord(ev[0],stream),"H2D start") ||
            !check(cudaMemcpyAsync(a,ha,bytes,cudaMemcpyHostToDevice,stream),"H2D A") ||
            (j.b && !check(cudaMemcpyAsync(b,hb,bytes,cudaMemcpyHostToDevice,stream),"H2D B")) ||
            !check(cudaEventRecord(ev[1],stream),"H2D end")) return false;
        if(j.kind==IDR_VADD) vadd<<<blocks,BLOCK,0,stream>>>(a,b,(uint32_t *)out,j.inputs);
        else if(j.kind==IDR_REDUCE) {
            sum_blocks<uint32_t><<<blocks,BLOCK,0,stream>>>(a,partial,j.inputs);
            if (!check(cudaGetLastError(),"first reduction")) return false;
            sum_blocks<uint64_t><<<1,BLOCK,0,stream>>>(partial,(uint64_t *)out,blocks);
        } else {
            dim3 block(TILE,TILE),grid((j.size+TILE-1)/TILE,(j.size+TILE-1)/TILE);
            matmul<<<grid,block,0,stream>>>(a,b,(uint32_t *)out,j.size);
        }
        return check(cudaGetLastError(),"kernel launch") &&
               check(cudaEventRecord(ev[2],stream),"kernel end") &&
               check(cudaMemcpyAsync(hout,out,j.output_bytes,cudaMemcpyDeviceToHost,stream),"D2H") &&
               check(cudaEventRecord(ev[3],stream),"D2H end");
    }
};

struct Origin {
    cudaEvent_t ev=nullptr;
    ~Origin(){ if(ev) (void)cudaEventDestroy(ev); }
};

bool number(const char *s,unsigned lo,unsigned hi,unsigned &n) {
    uint64_t v=0; if (!idr_gpu_u64(s,&v) || v<lo || v>hi) return false;
    n=(unsigned)v; return true;
}

bool process_serial(std::vector<Job> &jobs,unsigned first,unsigned count,void *reuse,
                    bool fresh,char *err,size_t cap) {
    for(unsigned i=first;i<first+count;i++) {
        void *ctx=reuse;
        uint64_t start=idr_workload_now_ns();
        if(fresh && !idr_cuda_open(&jobs[i].w,0,&ctx,err,cap)) return false;
        if(fresh) jobs[i].allocation_ns=idr_workload_now_ns()-start;
        IdrWorkloadTiming t{};
        bool ok=idr_cuda_run(ctx,&jobs[i].w,&t,err,cap);
        if(fresh) idr_cuda_close(ctx);
        if(!ok) return false;
    }
    return true;
}

bool process_pinned(std::vector<Job> &jobs,unsigned first,unsigned count,Slot *slots,
                    unsigned lanes,unsigned blocks,cudaEvent_t origin) {
    if (!check(cudaEventRecord(origin,0),"record origin") ||
        !check(cudaEventSynchronize(origin),"origin completion")) return false;
    for(unsigned i=0;i<count;i++) {
        auto &s=slots[i%lanes];
        if(!s.collect(origin) || !s.enqueue(jobs[first+i],i%lanes,blocks,origin)) return false;
    }
    for(unsigned i=0;i<lanes;i++) if(!slots[i].collect(origin)) return false;
    return true;
}
bool verify_jobs(std::vector<Job> &jobs,unsigned first,unsigned count) {
    for(unsigned i=first;i<first+count;i++) {
        if(!idr_workload_verify(&jobs[i].w)) {
            std::fprintf(stderr,"verification failed at job %u\n",i); return false;
        }
        jobs[i].digest=idr_workload_digest(&jobs[i].w);
    }
    return true;
}
}

int main(int argc,char **argv) {
    if(argc!=7) {
        std::fprintf(stderr,"usage: %s fresh|serial|pinned1|pinned2 vadd|reduce|matmul size seed warmups jobs\n",argv[0]); return 2;
    }
    const char *policy=argv[1],*kind=argv[2];
    bool fresh=!std::strcmp(policy,"fresh"),serial=!std::strcmp(policy,"serial");
    unsigned lanes=!std::strcmp(policy,"pinned2")?2:1;
    bool pinned=!std::strcmp(policy,"pinned1")||!std::strcmp(policy,"pinned2");
    IdrWorkloadKind k;
    if(!std::strcmp(kind,"vadd")) k=IDR_VADD;
    else if(!std::strcmp(kind,"reduce")) k=IDR_REDUCE;
    else if(!std::strcmp(kind,"matmul")) k=IDR_MATMUL;
    else return 2;
    unsigned n,seed,warm,count;
    if((!fresh&&!serial&&!pinned) || !number(argv[3],1,k==IDR_MATMUL?512:4194304,n) ||
       !number(argv[4],1,UINT32_MAX-32,seed) || !number(argv[5],0,8,warm) ||
       !number(argv[6],1,16,count)) return 2;
    uint64_t payload=0,limit=UINT64_MAX,total=0,free_bytes=0,budget=0;
    char err[256]={};
    const char *env=std::getenv(IDR_GPU_MEMORY_ENV);
    if (env && (!idr_gpu_u64(env,&limit)||!limit)) return 2;
    if(!idr_gpu_payload_bytes(kind,n,&payload) ||
       !idr_cuda_memory_info(0,&total,&free_bytes,err,sizeof err) ||
       !idr_gpu_effective_budget(limit,total,free_bytes,&budget) || payload*lanes>budget) {
        std::fprintf(stderr,"GPU memory admission rejected: %s\n",err); return 3;
    }

    // Host inputs and references are generated before timed execution.
    // Bound the total pageable payload (including reference) independently.
    uint64_t elements=k==IDR_MATMUL?(uint64_t)n*n:n;
    uint64_t host_bytes=elements*4*(k==IDR_REDUCE?1:2)+2*(k==IDR_REDUCE?8:elements*4);
    if(host_bytes*(warm+count)>512ULL*1024*1024) {
        std::fprintf(stderr,"host batch payload bound exceeded\n"); return 2;
    }
    std::vector<Job> jobs(warm+count);
    for(unsigned i=0;i<jobs.size();i++) {
        jobs[i].seed=seed+i;
        if(!idr_workload_create(&jobs[i].w,k,n,jobs[i].seed)) return 4;
        idr_workload_reference(&jobs[i].w);
        std::memset(jobs[i].w.out,0,jobs[i].w.output_bytes);
    }
    const auto &j=jobs[0].w;
    unsigned blocks=(unsigned)((j.inputs+BLOCK-1)/BLOCK);
    if(blocks>MAX_BLOCKS) blocks=MAX_BLOCKS;
    uint64_t pinned_bytes=pinned?lanes*(j.inputs*sizeof(uint32_t)*(j.b?2:1)+j.output_bytes):0;
    void *reuse=nullptr;
    Origin origin;
    Slot *slots=pinned?new(std::nothrow) Slot[lanes]:nullptr;
    uint64_t setup_start=idr_workload_now_ns();
    bool ok=true;
    if(serial) ok=idr_cuda_open(&j,0,&reuse,err,sizeof err)!=0;
    if(pinned) {
        ok=slots && check(cudaEventCreate(&origin.ev),"origin event");
        for(unsigned i=0;ok&&i<lanes;i++) ok=slots[i].open(j,blocks);
    }
    uint64_t setup_ns=idr_workload_now_ns()-setup_start;
    auto execute=[&](unsigned first,unsigned amount) {
        return pinned?process_pinned(jobs,first,amount,slots,lanes,blocks,origin.ev):
                      process_serial(jobs,first,amount,reuse,fresh,err,sizeof err);
    };
    if(ok && warm) ok=execute(0,warm)&&verify_jobs(jobs,0,warm);
    uint64_t begin=idr_workload_now_ns();
    if(ok) ok=execute(warm,count);
    uint64_t wall_ns=idr_workload_now_ns()-begin;
    uint64_t close_start=idr_workload_now_ns();
    idr_cuda_close(reuse); delete[] slots;
    uint64_t close_ns=idr_workload_now_ns()-close_start;
    if(!ok) { std::fprintf(stderr,"pipeline execution failed: %s\n",err); return 4; }
    if(!verify_jobs(jobs,warm,count)) return 5;
    // Timed region excludes references, verification, output and initial probe.
    // Pinned staging copies and per-job fresh alloc/free are INCLUDED in wall.
    std::printf("{\"record\":\"batch\",\"mode\":\"native\",\"backend\":\"cuda\",\"policy\":\"%s\",\"kind\":\"%s\","
                "\"size\":%u,\"seed\":%u,\"warmups\":%u,\"jobs\":%u,\"lanes\":%u,\"payload_bytes\":%" PRIu64
                ",\"reserved_bytes\":%" PRIu64 ",\"pinned_bytes\":%" PRIu64 ",\"budget_bytes\":%" PRIu64
                ",\"setup_ns\":%" PRIu64 ",\"wall_ns\":%" PRIu64 ",\"close_ns\":%" PRIu64 "}\n",
                policy,kind,n,seed,warm,count,lanes,payload,payload*lanes,pinned_bytes,budget,setup_ns,wall_ns,close_ns);
    for(unsigned i=warm;i<warm+count;i++) {
        auto &r=jobs[i];
        std::printf("{\"record\":\"job\",\"index\":%u,\"seed\":%u,\"lane\":%u,\"verified\":true,"
                    "\"digest\":\"%016" PRIx64 "\",\"allocation_ns\":%" PRIu64 ",\"events_ns\":[%" PRIu64
                    ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "]}\n",i-warm,r.seed,r.lane,r.digest,r.allocation_ns,
                    r.event_ns[0],r.event_ns[1],r.event_ns[2],r.event_ns[3]);
    }
    return std::fflush(stdout)==0&&!std::ferror(stdout)?0:4;
}
