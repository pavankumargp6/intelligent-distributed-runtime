#include <assert.h>
#include <stdio.h>
#include "scheduler.h"

static struct Task make_task(int id)
{
    struct Task t={.id=id,.argument_count=6};
    strcpy(t.command,"/opt/idr/idr-workload-auto");
    const char *a[]={"auto","matmul","512","1","0","1"};
    for (int i=0;i<6;i++) strcpy(t.arguments[i],a[i]);
    return t;
}
int main(void)
{
    struct IdrAutoEstimate e={0};
    uint64_t remain=0;
    assert(idr_auto_observe(&e,1000,2000) && e.mean_us==1250 && e.residual_us==250);
    assert(idr_auto_observe(&e,1000,2000) && e.mean_us==1438 && e.residual_us==375);
    assert(idr_auto_observe(&e,1000,2000) && e.mean_us==1579 && e.residual_us==422);
    assert(!idr_auto_observe(&e,1000,0) && e.observations==3);
    assert(!idr_auto_observe(&e,1000,IDR_AUTO_SERVICE_MAX+1));
    assert(idr_auto_remaining(4000000,10.0,11.0,&remain) && remain==3000000);
    assert(!idr_auto_remaining(4000000,10.0,14.0,&remain));
    assert(!idr_auto_remaining(0,10.0,11.0,&remain));
    enum IdrAutoPolicy policy;
    assert(idr_auto_policy_parse("confidence-eft",&policy) && policy==IDR_AUTO_CONFIDENCE_EFT);
    assert(!idr_auto_policy_parse("ewma-that-does-not-exist",&policy));

    struct TaskManager mgr={0}; struct WorkerPool pool={0}; struct WorkerRegistry reg={0};
    struct Scheduler s;
    assert(initialize_task_queue(&mgr.queue,16));
    assert(initialize_worker_pool(&pool,2)); assert(initialize_worker_registry(&reg,2));
    struct Worker cpu={.id=1,.resources={100,100,1024,1024}}, gpu=cpu;
    gpu.id=2; strcpy(cpu.cpu_workload_path,"/opt/idr/idr-workload");
    strcpy(gpu.cuda_workload_path,"/opt/idr/idr-workload-cuda");
    assert(add_worker(&pool,&cpu) && add_worker(&pool,&gpu));
    assert(register_worker(&reg,&cpu) && register_worker(&reg,&gpu));
    initialize_scheduler(&s,&mgr,&pool); s.registry=&reg;
    s.auto_profile.count=2;
    s.auto_profile.rows[0]=(struct IdrAutoRow){.kind="matmul",.size=512,.repeats=1,.compute_us=8000000};
    s.auto_profile.rows[1]=(struct IdrAutoRow){.kind="matmul",.size=512,.repeats=1,.compute_us=1000000,.cuda=1};
    struct InFlightEntry entry={.in_use=1,.worker_id=2,.task=make_task(1)};
    struct InFlightTable table={.entries=&entry,.capacity=1}; s.inflight=&table;
    entry.task.auto_prediction_us=2000000;
    entry.task.metrics.start_time=get_monotonic_time();
    assert(worker_reserve_slot(&reg,2));
    struct Task t=make_task(2),out; struct Worker *chosen=NULL;
    s.auto_policy=IDR_AUTO_STATIC_EFT;
    assert(submit_task(&mgr,&t));
    assert(!schedule_next_task_for_worker(&s,&out,1,&chosen)); /* cheaper busy GPU */
    assert(!schedule_next_task(&s,&out,&chosen));
    assert(mgr.queue.count==1 && worker_running_tasks(&reg,1)==0);
    entry.task.metrics.start_time=get_monotonic_time()-3.0;
    assert(schedule_next_task_for_worker(&s,&out,1,&chosen) && out.id==2); /* overrun fallback */
    assert(worker_release_slot(&reg,1));
    entry.task.metrics.start_time=get_monotonic_time();
    s.auto_policy=IDR_AUTO_IDLE_STATIC;
    assert(submit_task(&mgr,&t) && schedule_next_task(&s,&out,&chosen) && chosen->id==1);
    assert(worker_release_slot(&reg,1));
    assert(worker_release_slot(&reg,2));
    s.auto_policy=IDR_AUTO_ADAPTIVE_EFT;
    t.attempt=1; t.state=TASK_COMPLETED; t.metrics.start_time=1; t.auto_prediction_us=1000000;
    t.auto_backend_cuda=1;
    assert(scheduler_auto_complete(&s,&t,5000000));
    assert(scheduler_auto_service(&s,&t,1)==2000000);
    assert(scheduler_auto_complete(&s,&t,5000000));
    assert(scheduler_auto_complete(&s,&t,5000000));
    uint64_t mean=scheduler_auto_service(&s,&t,1);
    s.auto_policy=IDR_AUTO_CONFIDENCE_EFT;
    assert(scheduler_auto_service(&s,&t,1)>mean);
    t.attempt=2; assert(!scheduler_auto_complete(&s,&t,5000000));
    t.attempt=1; t.state=TASK_FAILED; assert(!scheduler_auto_complete(&s,&t,5000000));
    t.state=TASK_COMPLETED; t.exit_status=1; assert(!scheduler_auto_complete(&s,&t,5000000));
    t.exit_status=0; t.auto_prediction_us=0; assert(!scheduler_auto_complete(&s,&t,5000000));
    assert(s.auto_estimates[1].observations==3 && s.auto_estimates[0].observations==0);
    s.auto_policy=IDR_AUTO_STATIC_EFT;
    assert(scheduler_auto_service(&s,&t,1)==1000000);
    assert(!scheduler_auto_complete(&s,&t,5000000));
    /* New baselines keep frozen full-service predictions and do not learn. */
    s.auto_profile.rows[0].compute_us=300;
    s.auto_profile.rows[1].compute_us=1;
    s.auto_profile.rows[1].overhead_us=100000;
    t=make_task(42);
    for (int p=IDR_AUTO_FIRST_FIT;p<=IDR_AUTO_FORCED_CUDA;p++) {
        assert(idr_auto_policy_parse(idr_auto_policy_name(p),&policy) && policy==(enum IdrAutoPolicy)p);
        assert(!idr_auto_learns(policy));
    }
    s.auto_policy=IDR_AUTO_STATIC_EFT;
    assert(submit_task(&mgr,&t) && schedule_next_task(&s,&out,&chosen) && chosen->id==1);
    assert(worker_release_slot(&reg,1));
    s.auto_policy=IDR_AUTO_COMPUTE_ONLY;
    assert(submit_task(&mgr,&t) && schedule_next_task(&s,&out,&chosen) && chosen->id==2);
    assert(worker_release_slot(&reg,2));
    s.auto_profile.rows[0].compute_us=0;
    s.auto_profile.rows[0].overhead_us=300;
    assert(submit_task(&mgr,&t) && schedule_next_task(&s,&out,&chosen) && chosen->id==1);
    assert(worker_release_slot(&reg,1));
    s.auto_policy=IDR_AUTO_FIRST_FIT;
    assert(submit_task(&mgr,&t) && schedule_next_task(&s,&out,&chosen) && chosen->id==1);
    assert(worker_release_slot(&reg,1));
    s.auto_policy=IDR_AUTO_FORCED_CUDA;
    assert(submit_task(&mgr,&t));
    assert(!schedule_next_task_for_worker(&s,&out,1,&chosen));
    assert(schedule_next_task_for_worker(&s,&out,2,&chosen) && chosen->id==2);
    assert(worker_release_task(&reg,2,t.id));
    s.auto_policy=IDR_AUTO_FORCED_CPU;
    assert(submit_task(&mgr,&t));
    assert(!schedule_next_task_for_worker(&s,&out,2,&chosen));
    assert(schedule_next_task_for_worker(&s,&out,1,&chosen) && chosen->id==1);
    assert(worker_release_task(&reg,1,t.id));
    s.auto_policy=IDR_AUTO_SAMPLED_LEAST_OCCUPIED;
    /* Fix a seed whose two draws both choose GPU. With a live busy
     * forecast the CPU pull defers; expired forecasts remove GPU. */
    for (s.auto_sample_seed=1;s.auto_sample_seed<1000;s.auto_sample_seed++) {
        if (idr_auto_draw_rank(s.auto_sample_seed,t.id,2,0)<idr_auto_draw_rank(s.auto_sample_seed,t.id,1,0) &&
            idr_auto_draw_rank(s.auto_sample_seed,t.id,2,1)<idr_auto_draw_rank(s.auto_sample_seed,t.id,1,1)) break;
    }
    assert(s.auto_sample_seed<1000);
    entry.task.auto_prediction_us=2000000;
    entry.task.metrics.start_time=get_monotonic_time();
    assert(worker_reserve_slot(&reg,2) && submit_task(&mgr,&t));
    assert(!schedule_next_task_for_worker(&s,&out,1,&chosen));
    assert(!schedule_next_task_for_worker(&s,&out,1,&chosen));
    entry.task.metrics.start_time=get_monotonic_time()-3;
    assert(schedule_next_task_for_worker(&s,&out,1,&chosen) && out.id==t.id);
    assert(worker_release_slot(&reg,1) && worker_release_slot(&reg,2));
    assert(submit_task(&mgr,&t) && schedule_next_task(&s,&out,&chosen) && chosen->id==2);
    assert(worker_release_slot(&reg,2));
    destroy_task_queue(&mgr.queue); destroy_worker_pool(&pool); destroy_worker_registry(&reg);
    puts("PASS: static/EWMA/confidence arithmetic, frozen residual queue delay, busy deferral, overrun fallback, successful first-attempt-only updates and backend isolation");
}
