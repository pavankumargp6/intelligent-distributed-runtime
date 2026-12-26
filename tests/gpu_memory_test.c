#include <assert.h>
#include <stdio.h>
#include "scheduler.h"
#include "worker_registration.h"
#include "workload_routing.h"

#define GPU "/opt/idr/idr-workload-cuda"
#define CPU "/opt/idr/idr-workload"
#define AUTO "/opt/idr/idr-workload-auto"
static struct Task job(int id,int auto_mode,const char *size)
{
    struct Task t={.id=id,.priority=10,.argument_count=auto_mode?6:7};
    strcpy(t.command,auto_mode?AUTO:GPU);
    const char *args[]={auto_mode?"auto":"cuda","vadd",size,"7101","0","1","0"};
    for (int i=0;i<t.argument_count;i++) strcpy(t.arguments[i],args[i]);
    return t;
}
int main(void)
{
    uint64_t x;
    assert(idr_gpu_payload_bytes("vadd",4194304,&x) && x==50331648);
    assert(idr_gpu_payload_bytes("matmul",512,&x) && x==3145728);
    assert(idr_gpu_payload_bytes("reduce",257,&x) && x==1052);
    assert(idr_gpu_payload_bytes("reduce",4194304,&x) && x==16785416);
    assert(!idr_gpu_payload_bytes("matmul",513,&x));
    assert(!idr_gpu_payload_bytes("vadd",UINT64_MAX,&x));
    assert(!idr_gpu_payload_bytes("bad",1,&x));
    assert(!idr_gpu_u64("18446744073709551616",&x));
    assert(!idr_gpu_u64("-1",&x) && !idr_gpu_u64("+1",&x));
    assert(idr_gpu_u64("18446744073709551615",&x) && x==UINT64_MAX);
    assert(!idr_gpu_effective_budget(1,100,101,&x));
    assert(!idr_gpu_effective_budget(1,IDR_GPU_GUARD_BYTES,IDR_GPU_GUARD_BYTES,&x));
    assert(idr_gpu_effective_budget(20,IDR_GPU_GUARD_BYTES+10,IDR_GPU_GUARD_BYTES+10,&x) && x==10);
    struct Worker cpu={.id=1,.resources={100,100,1024,1024}},gpu=cpu,parsed={0};
    gpu.id=2; gpu.gpu_memory_budget_bytes=12288;
    strcpy(cpu.cpu_workload_path,CPU); strcpy(gpu.cuda_workload_path,GPU);
    char msg[512]; int running,cap;
    assert(build_worker_registration_with_load(&gpu,0,1,msg,sizeof msg));
    assert(parse_worker_registration_with_load(msg,&parsed,&running,&cap));
    assert(parsed.gpu_memory_budget_bytes==12288 && cap==1 &&
           !strcmp(idr_registration_ack(&parsed),"REGISTER_ACK|CUDA_MEM_V1"));
    const char *bad[]={
        "REGISTER|2|100|1024|0|1|CUDA_MEM_V1|" GPU "|0",
        "REGISTER|2|100|1024|0|2|CUDA_MEM_V1|" GPU "|1",
        "REGISTER|2|100|1024|0|1|CUDA_MEM_V1|" GPU "|-1",
        "REGISTER|2|100|1024|0|1|CUDA_MEM_V1|" GPU "|18446744073709551616",
        "REGISTER|2|100|1024|0|1|CUDA_MEM_V1|" GPU "|1|extra",
        "REGISTER|2|100|1024|0|1|CUDA_MEM_V1|" CPU "|1",
        "REGISTER|2|100|1024|0|1|CUDA_MEM_V1|" GPU,
        "REGISTER|2|100|1024|0|1|CUDA_V1|" GPU "|1"
    };
    for (size_t i=0;i<sizeof bad/sizeof *bad;i++) {
        assert(!parse_worker_registration_with_load(bad[i],&parsed,&running,&cap));
        assert(!parse_worker_registration(bad[i],&parsed));
    }
    assert(parse_worker_registration_with_load("REGISTER|2|100|1024|0|1|CUDA_V1|" GPU,&parsed,&running,&cap));
    assert(!parsed.gpu_memory_budget_bytes);
    for (int global=0;global<2;global++) {
        struct TaskManager mgr={0}; struct WorkerPool pool={0}; struct WorkerRegistry reg={0}; struct Scheduler s;
        assert(initialize_task_queue(&mgr.queue,8) && initialize_worker_pool(&pool,2) && initialize_worker_registry(&reg,2));
        assert(add_worker(&pool,&cpu) && add_worker(&pool,&gpu) && register_worker(&reg,&cpu) && register_worker(&reg,&gpu));
        initialize_scheduler(&s,&mgr,&pool); s.registry=&reg;
        s.auto_profile.count=2;
        s.auto_profile.rows[0]=(struct IdrAutoRow){.kind="vadd",.size=2048,.repeats=1,.compute_us=100};
        s.auto_profile.rows[1]=(struct IdrAutoRow){.kind="vadd",.size=2048,.repeats=1,.compute_us=1,.cuda=1};
        struct Task big=job(1,0,"2048"),small=job(2,0,"1024"),a=job(3,1,"2048"),out;
        struct Worker *selected=NULL;
        big.priority=99;
        assert(!worker_reserve_slot(&reg,2) && !worker_reserve_task(&reg,2,&big));
        assert(worker_gpu_reserved_bytes(&reg,2)==0);
        assert(submit_task(&mgr,&big) && submit_task(&mgr,&small));
        assert((global?schedule_next_task(&s,&out,&selected):schedule_next_task_for_worker(&s,&out,2,&selected)) && out.id==2);
        assert(worker_gpu_reserved_bytes(&reg,2)==12288 && worker_running_tasks(&reg,2)==1);
        assert(worker_update_load(&reg,2,0,99) && worker_max_running_tasks(&reg,2)==1);
        assert(!worker_reserve_task(&reg,2,&small) && worker_gpu_reserved_bytes(&reg,2)==12288);
        assert(worker_release_slot(&reg,2) && worker_release_slot(&reg,2) && !worker_gpu_reserved_bytes(&reg,2));
        assert(submit_task(&mgr,&a));
        for (int p=0;p<=IDR_AUTO_COMPUTE_ONLY;p++) {
            s.auto_policy=(enum IdrAutoPolicy)p;
            assert(!schedule_next_task_for_worker(&s,&out,2,&selected));
        }
        assert((global?schedule_next_task(&s,&out,&selected):schedule_next_task_for_worker(&s,&out,1,&selected)) && out.id==3 && selected->id==1);
        assert(worker_release_slot(&reg,1) && !worker_gpu_reserved_bytes(&reg,1));
        struct Worker upgraded=gpu; upgraded.gpu_memory_budget_bytes=24576;
        assert(add_worker(&pool,&upgraded) && register_worker(&reg,&upgraded));
        s.auto_policy=IDR_AUTO_STATIC_EFT;
        assert(schedule_next_task_for_worker(&s,&out,2,&selected) && out.id==1);
        assert(worker_gpu_reserved_bytes(&reg,2)==24576);
        reg.workers[1].status=WORKER_UNAVAILABLE;
        assert(!worker_reserve_task(&reg,2,&small));
        assert(worker_release_slot(&reg,2) && !worker_gpu_reserved_bytes(&reg,2));
        assert(register_worker(&reg,&upgraded) && worker_reserve_task(&reg,2,&small));
        assert(register_worker(&reg,&gpu) && !worker_gpu_reserved_bytes(&reg,2) && !worker_running_tasks(&reg,2));
        destroy_task_queue(&mgr.queue); destroy_worker_pool(&pool); destroy_worker_registry(&reg);
    }
    puts("PASS: bounded payloads, strict capability, budget boundary, explicit pending, auto fallback across policies, single-slot reservation, heartbeat and release/re-registration");
}
