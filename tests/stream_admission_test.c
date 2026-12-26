#include <assert.h>
#include <stdio.h>
#include "scheduler.h"
#include "worker_registration.h"
#include "workload_routing.h"
#define GPU "/opt/idr/idr-workload-cuda"
static struct Task job(int id,const char *size)
{
    struct Task t={.id=id,.priority=1,.argument_count=7};
    strcpy(t.command,GPU);
    const char *args[]={"cuda","vadd",size,"1","0","1","0"};
    for(int i=0;i<7;i++) strcpy(t.arguments[i],args[i]);
    return t;
}
int main(void)
{
    struct Worker w={.id=2,.resources={100,100,1024,1024},.gpu_memory_budget_bytes=32,.cuda_stream_slots=2},parsed={0};
    strcpy(w.cuda_workload_path,GPU);
    int running,cap; char b[512];
    assert(build_worker_registration_with_load(&w,0,2,b,sizeof b));
    assert(parse_worker_registration_with_load(b,&parsed,&running,&cap));
    assert(parsed.cuda_stream_slots==2 && cap==2 && !strcmp(idr_registration_ack(&parsed),"REGISTER_ACK|CUDA_STREAM_V1"));
    const char *bad[]={
      "REGISTER|2|100|1024|0|3|CUDA_STREAM_V1|" GPU "|32",
      "REGISTER|2|100|1024|0|2|CUDA_STREAM_V1|" GPU "|31",
      "REGISTER|2|100|1024|1|2|CUDA_STREAM_V1|" GPU "|32",
      "REGISTER|2|100|1024|0|2|CUDA_STREAM_V1|" GPU "|67108872",
      "REGISTER|2|100|1024|0|2|CUDA_MEM_V1|" GPU "|32"};
    for(unsigned i=0;i<sizeof bad/sizeof *bad;i++) assert(!parse_worker_registration_with_load(bad[i],&parsed,&running,&cap));
    for(int global=0;global<2;global++) {
        struct WorkerRegistry r={0}; struct WorkerPool p={0}; struct TaskManager m={0}; struct Scheduler s;
        assert(initialize_worker_registry(&r,2) && initialize_worker_pool(&p,2) && initialize_task_queue(&m.queue,8));
        assert(register_worker(&r,&w) && add_worker(&p,&w));
        initialize_scheduler(&s,&m,&p); s.registry=&r;
        struct Task a=job(1,"1"),bjob=job(2,"2"),c=job(3,"1"),out;
        struct Worker *selected=NULL;
        bjob.priority=100;
        assert(worker_reserve_task(&r,2,&a));
        assert(worker_gpu_reserved_bytes(&r,2)==16 && !worker_can_reserve_task(&r,2,&bjob));
        assert(!worker_reserve_task(&r,2,&a)); // duplicate
        assert(submit_task(&m,&bjob) && submit_task(&m,&c));
        assert((global?schedule_next_task(&s,&out,&selected):schedule_next_task_for_worker(&s,&out,2,&selected)) && out.id==3);
        assert(worker_gpu_reserved_bytes(&r,2)==32 && worker_running_tasks(&r,2)==2);
        assert(worker_update_load(&r,2,0,99) && worker_max_running_tasks(&r,2)==2);
        assert(!worker_release_slot(&r,2) && !worker_release_task(&r,2,999));
        assert(worker_release_task(&r,2,3) && !worker_release_task(&r,2,3));
        assert(worker_gpu_reserved_bytes(&r,2)==16 && worker_running_tasks(&r,2)==1);
        assert(!schedule_next_task_for_worker(&s,&out,2,&selected)); // blocked by remaining bytes
        assert(worker_release_task(&r,2,1) && schedule_next_task_for_worker(&s,&out,2,&selected) && out.id==2);
        assert(worker_gpu_reserved_bytes(&r,2)==24);
        assert(register_worker(&r,&w) && !worker_gpu_reserved_bytes(&r,2) && !worker_running_tasks(&r,2));
        destroy_worker_registry(&r); destroy_worker_pool(&p); destroy_task_queue(&m.queue);
    }
    puts("PASS two task-keyed reservations, aligned exact fit, out-of-order/duplicate release, feasible FIFO scan and fixed capability");
}
