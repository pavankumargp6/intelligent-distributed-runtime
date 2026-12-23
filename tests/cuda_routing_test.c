#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "scheduler.h"
#include "worker_registration.h"
#include "workload_routing.h"

#define GPU_PATH "/opt/idr/idr-workload-cuda"

static struct Task gpu_task(int id, int priority)
{
    struct Task t = {.id=id,.priority=priority,.argument_count=7};
    strcpy(t.command,GPU_PATH);
    const char *args[]={"cuda","matmul","128","3001","0","1","0"};
    for (int i=0;i<7;i++) strcpy(t.arguments[i],args[i]);
    return t;
}

static void registration(void)
{
    struct Worker w={0}, parsed={0};
    w.id=2; w.resources.total_cpu_percent=100; w.resources.total_memory_mb=4096;
    strcpy(w.cuda_workload_path,GPU_PATH);
    char message[WORKER_REGISTRATION_MESSAGE_SIZE];
    int running,cap;
    assert(build_worker_registration_with_load(&w,0,1,message,sizeof(message)));
    assert(!build_worker_registration_with_load(&w,0,2,message,sizeof(message)));
    assert(build_worker_registration_with_load(&w,0,1,message,sizeof(message)));
    assert(parse_worker_registration_with_load(message,&parsed,&running,&cap));
    assert(cap==1 && running==0 && !strcmp(parsed.cuda_workload_path,GPU_PATH));
    assert(!parse_worker_registration(message,&parsed));
    const char *invalid[]={
        "REGISTER|2|100|4096|0|2|CUDA_V1|" GPU_PATH,
        "REGISTER|2|100|4096|1|1|CUDA_V1|" GPU_PATH,
        "REGISTER|2|100|4096|0|1|CUDA_V2|" GPU_PATH,
        "REGISTER|2|100|4096|0|1|CUDA_V1|relative/idr-workload-cuda",
        "REGISTER|2|100|4096|0|1|CUDA_V1|" GPU_PATH "|extra",
        "REGISTER|2|100|4096|0|1|CUDA_V1",
        "REGISTER|2147483648|100|4096|0|1",
        "REGISTER|2|nan|4096|0|1",
        "REGISTER|2|inf|4096",
        "REGISTER|2|100|4096|bad|1"
    };
    for (size_t i=0;i<sizeof(invalid)/sizeof(invalid[0]);i++) {
        assert(!parse_worker_registration_with_load(invalid[i],&parsed,&running,&cap));
        assert(!parse_worker_registration(invalid[i],&parsed));
    }
    assert(parse_worker_registration("REGISTER|2|100|4096",&parsed));
    assert(!parsed.cuda_workload_path[0]);
    assert(parse_worker_registration_with_load("REGISTER|2|100|4096|0|4",&parsed,&running,&cap));
    assert(cap==4 && !parsed.cuda_workload_path[0]);
    puts("PASS: versioned CUDA registration, strict rejection, legacy CPU downgrade only on explicit registration");
}

static void scheduling(int global)
{
    struct TaskManager mgr={0};
    struct WorkerPool pool={0};
    struct WorkerRegistry reg={0};
    struct Scheduler s;
    struct Worker cpu={.id=1,.resources={.available_cpu_percent=100,.available_memory_mb=4096}},
                  gpu=cpu;
    gpu.id=2; strcpy(gpu.cuda_workload_path,GPU_PATH);
    assert(initialize_task_queue(&mgr.queue,8));
    assert(initialize_worker_pool(&pool,2));
    assert(initialize_worker_registry(&reg,2));
    assert(add_worker(&pool,&cpu) && register_worker(&reg,&cpu));
    assert(add_worker(&pool,&gpu) && register_worker(&reg,&gpu));
    initialize_scheduler(&s,&mgr,&pool); s.registry=&reg;
    assert(worker_update_load(&reg,2,0,99));
    assert(worker_max_running_tasks(&reg,2)==1);
    struct Task g1=gpu_task(10,10), g2=gpu_task(11,10), c={.id=20,.priority=1}, bad=gpu_task(12,99);
    strcpy(c.command,"/bin/true");
    strcpy(bad.arguments[6],"1");
    assert(!idr_cuda_task_valid(&bad));
    assert(!idr_worker_task_compatible(&gpu,&bad));
    strcpy(bad.arguments[6],"0"); strcpy(bad.command,"/other/idr-workload-cuda");
    assert(idr_cuda_task_valid(&bad) && !idr_worker_task_compatible(&gpu,&bad));
    assert(!idr_worker_task_compatible(&cpu,&g1));
    assert(submit_task(&mgr,&g1) && submit_task(&mgr,&g2) && submit_task(&mgr,&c));
    struct Worker *w=NULL;
    struct Task out;
    if (global) {
        assert(schedule_next_task(&s,&out,&w) && out.id==10 && w->id==2);
        assert(schedule_next_task(&s,&out,&w) && out.id==20 && w->id==1);
        assert(!schedule_next_task(&s,&out,&w)); /* CUDA capacity occupied */
    } else {
        assert(schedule_next_task_for_worker(&s,&out,1,&w) && out.id==20 && w->id==1);
        assert(!schedule_next_task_for_worker(&s,&out,1,&w));
        assert(schedule_next_task_for_worker(&s,&out,2,&w) && out.id==10 && w->id==2);
        assert(!schedule_next_task_for_worker(&s,&out,2,&w));
    }
    assert(worker_running_tasks(&reg,2)==1 && mgr.queue.count==1);
    assert(worker_release_slot(&reg,2));
    reg.workers[1].status=WORKER_UNAVAILABLE;
    assert(!schedule_next_task_for_worker(&s,&out,2,&w));
    assert(!schedule_next_task(&s,&out,&w));
    assert(worker_running_tasks(&reg,2)==0 && mgr.queue.count==1);
    /* Re-registration with CPU-only profile must not retain GPU eligibility. */
    struct Worker replacement=cpu; replacement.id=2;
    assert(add_worker(&pool,&replacement) && register_worker(&reg,&replacement));
    assert(!schedule_next_task(&s,&out,&w));
    assert(add_worker(&pool,&gpu) && register_worker(&reg,&gpu));
    assert(schedule_next_task_for_worker(&s,&out,2,&w) && out.id==11);
    assert(worker_release_slot(&reg,1) && worker_release_slot(&reg,2));
    assert(mgr.queue.count==0 && worker_running_tasks(&reg,2)==0);
    destroy_task_queue(&mgr.queue); destroy_worker_pool(&pool); destroy_worker_registry(&reg);
}

int main(void)
{
    registration(); scheduling(0); scheduling(1);
    puts("PASS: global and pull routing, priority/FIFO, dedicated capacity, unavailable worker and re-registration");
    return 0;
}
