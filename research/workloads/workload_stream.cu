/* Phase 4H experimental persistent fixed arena: independent task streams,
 * one context, two inward-growing aligned device segments. No cudaMalloc
 * or cudaDeviceSynchronize in the hot path. Host staging is bounded. */
#include "workload.h"
#include "workload_service.h"
#include "../../src/gpu_memory.h"
#include "../../src/persistent_protocol.h"
#include <cuda_runtime.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cinttypes>
#include <climits>
#include <poll.h>
#include <unistd.h>
namespace {
#include "workload_kernels.cuh"
bool ok(cudaError_t e,const char *where) {
    if(e==cudaSuccess) return true;
    std::fprintf(stderr,"stream CUDA %s: %s\n",where,cudaGetErrorString(e)); return false;
}
bool number(const char *s,uint64_t lo,uint64_t hi,uint64_t &v)
{ return idr_gpu_u64(s,&v) && v>=lo && v<=hi; }
const char *names[]={"vadd","reduce","matmul"};
struct Slot {
    cudaStream_t stream=nullptr;
    cudaEvent_t ev[4]{};
    unsigned char *host=nullptr;
    IdrWorkload job{};
    bool active=false;
    uint64_t id=0,epoch=0,seed=0,warm=0,repeats=0,rep=0,payload=0,aligned=0,begin=0;
    unsigned char *device=nullptr;
    unsigned blocks=0;
    uint32_t *a=nullptr,*b=nullptr,*ha=nullptr,*hb=nullptr;
    void *out=nullptr,*hout=nullptr;
    uint64_t *partial=nullptr;
    ~Slot() {
        if(stream) (void)cudaStreamSynchronize(stream);
        for(auto e:ev) if(e) (void)cudaEventDestroy(e);
        if(stream) (void)cudaStreamDestroy(stream);
        if(host) (void)cudaFreeHost(host);
        idr_workload_destroy(&job);
    }
    bool setup(size_t budget) {
        if(!ok(cudaStreamCreateWithFlags(&stream,cudaStreamNonBlocking),"create stream") ||
           !ok(cudaMallocHost((void **)&host,budget),"pin staging")) return false;
        for(auto &e:ev) if(!ok(cudaEventCreate(&e),"create event")) return false;
        return true;
    }
    void layout() {
        size_t input=job.inputs*sizeof(uint32_t);
        blocks=(unsigned)((job.inputs+BLOCK-1)/BLOCK);
        if(blocks>MAX_BLOCKS) blocks=MAX_BLOCKS;
        // Output and reduction scratch precede inputs so every uint64_t
        // is 8-byte aligned even when the input length is odd.
        out=device; hout=host;
        size_t offset=job.output_bytes;
        partial=nullptr;
        if(job.kind==IDR_REDUCE) {
            partial=(uint64_t *)(device+offset);
            offset+=blocks*sizeof(uint64_t);
        }
        a=(uint32_t *)(device+offset); ha=(uint32_t *)(host+offset);
        b=job.b?(uint32_t *)(device+offset+input):nullptr;
        hb=job.b?(uint32_t *)(host+offset+input):nullptr;
        std::memcpy(ha,job.a,input);
        if(hb) std::memcpy(hb,job.b,input);
    }
    bool enqueue() {
        begin=idr_workload_now_ns();
        size_t bytes=job.inputs*sizeof(uint32_t);
        if(!ok(cudaEventRecord(ev[0],stream),"H2D start") ||
           !ok(cudaMemcpyAsync(a,ha,bytes,cudaMemcpyHostToDevice,stream),"H2D A") ||
           (b && !ok(cudaMemcpyAsync(b,hb,bytes,cudaMemcpyHostToDevice,stream),"H2D B")) ||
           !ok(cudaEventRecord(ev[1],stream),"H2D end")) return false;
        if(job.kind==IDR_VADD) vadd<<<blocks,BLOCK,0,stream>>>(a,b,(uint32_t *)out,job.inputs);
        else if(job.kind==IDR_REDUCE) {
            sum_blocks<uint32_t><<<blocks,BLOCK,0,stream>>>(a,partial,job.inputs);
            if(!ok(cudaGetLastError(),"first reduction")) return false;
            sum_blocks<uint64_t><<<1,BLOCK,0,stream>>>(partial,(uint64_t *)out,blocks);
        } else {
            dim3 block(TILE,TILE),grid((job.size+TILE-1)/TILE,(job.size+TILE-1)/TILE);
            matmul<<<grid,block,0,stream>>>(a,b,(uint32_t *)out,job.size);
        }
        return ok(cudaGetLastError(),"kernel launch") && ok(cudaEventRecord(ev[2],stream),"kernel end") &&
               ok(cudaMemcpyAsync(hout,out,job.output_bytes,cudaMemcpyDeviceToHost,stream),"D2H") &&
               ok(cudaEventRecord(ev[3],stream),"D2H end");
    }
    // Return 0 not ready, 1 repeat completed, -1 failed.
    int collect(cudaEvent_t origin,unsigned lane) {
        cudaError_t q=cudaEventQuery(ev[3]);
        if(q==cudaErrorNotReady) return 0;
        if(!ok(q,"completion query")) return -1;
        uint64_t e[4];
        for(unsigned i=0;i<4;i++) {
            float ms;
            if(!ok(cudaEventElapsedTime(&ms,origin,ev[i]),"elapsed") || !(ms>=0)) return -1;
            e[i]=(uint64_t)(ms*1e6+0.5);
            if(i && e[i]<e[i-1]) return -1;
        }
        std::memcpy(job.out,hout,job.output_bytes);
        if(!idr_workload_verify(&job)) return -1;
        if(rep>=warm) {
            std::printf("{\"contract\":1,\"mode\":\"native\",\"backend\":\"cuda\",\"stream_service\":1,"
                "\"task_id\":%" PRIu64 ",\"epoch\":%" PRIu64 ",\"pid\":%d,\"slot\":%u,"
                "\"workload\":\"%s\",\"size\":%u,\"seed\":%" PRIu64 ",\"repeat\":%" PRIu64 ",\"device\":0,"
                "\"verified\":true,\"digest\":\"%016" PRIx64 "\",\"payload_bytes\":%" PRIu64 ",\"reserved_bytes\":%" PRIu64 ","
                "\"h2d_ns\":%" PRIu64 ",\"compute_ns\":%" PRIu64 ",\"d2h_ns\":%" PRIu64 ",\"total_ns\":%" PRIu64 ","
                "\"event_ns\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "]}\n",
                id,epoch,(int)getpid(),lane,names[job.kind],job.size,seed,rep-warm,idr_workload_digest(&job),
                payload,aligned,e[1]-e[0],e[2]-e[1],e[3]-e[2],idr_workload_now_ns()-begin,e[0],e[1],e[2],e[3]);
            if(std::fflush(stdout) || std::ferror(stdout)) return -1;
        }
        ++rep;
        return 1;
    }
};
struct Arena {
    unsigned char *device=nullptr;
    cudaEvent_t origin=nullptr;
    ~Arena() { if(origin) (void)cudaEventDestroy(origin); if(device) (void)cudaFree(device); }
};

int serve(unsigned count,uint64_t budget,Arena &arena,Slot *slots) {
    char packet[IDR_PERSISTENT_PACKET],*f[9];
    int fd=STDIN_FILENO;
    std::snprintf(packet,sizeof packet,"READY_STREAM_V1|%" PRIu64 "|%u",budget,count);
    std::printf("{\"stream_service\":1,\"event\":\"stream_ready\",\"pid\":%d,\"slots\":%u,\"arena_bytes\":%" PRIu64
        ",\"pinned_bytes\":%" PRIu64 "}\n",(int)getpid(),count,budget,budget*count);
    if(std::fflush(stdout) || !idr_packet_send(fd,packet)) return 4;
    for(;;) {
        unsigned active=0;
        uint64_t occupied=0;
        for(unsigned i=0;i<count;i++) {
            Slot &s=slots[i];
            if(!s.active) continue;
            int r=s.collect(arena.origin,i);
            if(r<0) return 4;
            if(r && s.rep==s.warm+s.repeats) {
                // Event has completed, host result verified and logging flushed.
                idr_workload_destroy(&s.job);
                s.job={};
                std::snprintf(packet,sizeof packet,"DONE_STREAM_V1|%u|%" PRIu64 "|%" PRIu64 "|0",i,s.id,s.epoch);
                s.active=false;
                if(!idr_packet_send(fd,packet)) return 4;
                continue;
            }
            if(r && !s.enqueue()) return 4;
            active++;
            occupied+=s.aligned;
        }
        pollfd p{fd,POLLIN,0};
        int ready=poll(&p,1,active?1:-1);
        if(ready<0 && errno==EINTR) continue;
        if(ready<0) return 4;
        if(!ready) continue;
        int n=idr_packet_recv(fd,packet,1);
        if(!n) return 0;
        if(n==-2) continue;
        if(n<0 || !idr_packet_fields(packet,f,9) || std::strcmp(f[0],"RUN_STREAM_V1")) return 2;
        uint64_t lane,id,epoch,size,seed,warm,reps,payload;
        unsigned k;
        for(k=0;k<3;k++) if(!std::strcmp(f[4],names[k])) break;
        if(k==3 || !number(f[1],0,count-1,lane) || !number(f[2],1,INT_MAX,id) ||
           !number(f[3],1,INT_MAX,epoch) || !number(f[5],1,k==IDR_MATMUL?512:4194304,size) ||
           !number(f[6],1,UINT32_MAX,seed) || !number(f[7],0,100,warm) || !number(f[8],1,1000,reps) ||
           !idr_gpu_payload_bytes(names[k],size,&payload) || slots[lane].active) return 2;
        for(unsigned i=0;i<count;i++) if(slots[i].active && slots[i].id==id) return 2;
        uint64_t aligned=idr_stream_aligned_bytes(payload);
        if(occupied>budget || aligned>budget-occupied) return 3;
        Slot &s=slots[lane];
        s.id=id; s.epoch=epoch; s.seed=seed; s.warm=warm; s.repeats=reps; s.rep=0; s.payload=payload; s.aligned=aligned;
        s.device=arena.device+(lane?budget-aligned:0);
        if(!idr_workload_create(&s.job,(IdrWorkloadKind)k,(unsigned)size,(uint32_t)seed)) return 4;
        idr_workload_reference(&s.job);
        s.layout(); s.active=true;
        if(!s.enqueue()) return 4;
        std::printf("{\"stream_service\":1,\"event\":\"stream_enqueued\",\"pid\":%d,\"slot\":%" PRIu64
            ",\"task_id\":%" PRIu64 ",\"epoch\":%" PRIu64 ",\"active\":%u,\"occupied_bytes\":%" PRIu64 "}\n",
            (int)getpid(),lane,id,epoch,active+1,occupied+aligned);
        if(std::fflush(stdout)) return 4;
    }
}
}

extern "C" int idr_workload_serve_stream(void)
{
    uint64_t requested,count,total,free_bytes,budget;
    char err[256]={};
    int type=0; socklen_t len=sizeof type;
    if(getsockopt(STDIN_FILENO,SOL_SOCKET,SO_TYPE,&type,&len) || type!=SOCK_SEQPACKET ||
       !number(std::getenv(IDR_STREAM_SLOTS_ENV),1,IDR_STREAM_MAX_SLOTS,count) ||
       !number(std::getenv(IDR_GPU_MEMORY_ENV),8,IDR_STREAM_MAX_BUDGET,requested) ||
       !idr_cuda_memory_info(0,&total,&free_bytes,err,sizeof err) ||
       !idr_gpu_effective_budget(requested,total,free_bytes,&budget)) return 3;
    budget&=~UINT64_C(7);
    if(!budget) return 3;
    Arena arena; // slot destructors run before freeing arena
    Slot slots[IDR_STREAM_MAX_SLOTS];
    if(!ok(cudaMalloc((void **)&arena.device,budget),"device arena") ||
       !ok(cudaEventCreate(&arena.origin),"origin event")) return 3;
    for(unsigned i=0;i<count;i++) if(!slots[i].setup(budget)) return 3;
    if(!ok(cudaEventRecord(arena.origin,0),"origin record") ||
       !ok(cudaEventSynchronize(arena.origin),"origin synchronize")) return 3;
    return serve((unsigned)count,budget,arena,slots);
}
