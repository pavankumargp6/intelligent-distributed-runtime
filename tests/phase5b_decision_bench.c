/* Synthetic worker-count scaling of the real worker-pull scheduler.
 * Measures one queued auto task, no network/WAL and no trace logging.
 * All workers are CPU-capable synthetic registry entries, not hardware. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "scheduler.h"
#include "log.h"

#define SAMPLES 2000
static uint64_t ns(void)
{
    struct timespec ts;
    assert(clock_gettime(CLOCK_MONOTONIC,&ts)==0);
    return (uint64_t)ts.tv_sec*1000000000ULL+(uint64_t)ts.tv_nsec;
}
static int cmp(const void *a,const void *b)
{
    uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;
    return (x>y)-(x<y);
}
int main(void)
{
    uint64_t values[SAMPLES],empty[SAMPLES];
    log_set_level(LOG_NONE);
    for (int i=0;i<SAMPLES;i++) {
        uint64_t start=ns(),end=ns();
        empty[i]=end-start;
    }
    qsort(empty,SAMPLES,sizeof(*empty),cmp);
    puts("workers,samples,median_pull_ns,p95_pull_ns,median_empty_clock_ns");
    for (int count=2;count<=128;count*=2) {
        struct TaskManager mgr={0};
        struct WorkerPool pool={0};
        struct WorkerRegistry reg={0};
        struct Scheduler s;
        assert(initialize_task_queue(&mgr.queue,2));
        assert(initialize_worker_pool(&pool,(size_t)count));
        assert(initialize_worker_registry(&reg,(size_t)count));
        for (int i=1;i<=count;i++) {
            struct Worker w={.id=i,.resources={100,100,1024,1024}};
            strcpy(w.cpu_workload_path,"/opt/idr/idr-workload");
            assert(add_worker(&pool,&w) && register_worker(&reg,&w));
        }
        initialize_scheduler(&s,&mgr,&pool); s.registry=&reg;
        s.auto_policy=IDR_AUTO_STATIC_EFT;
        s.auto_profile.count=1;
        s.auto_profile.rows[0]=(struct IdrAutoRow){.kind="matmul",.size=512,.repeats=1,.compute_us=1000};
        const char *a[]={"auto","matmul","512","1","0","1"};
        for (int i=-100;i<SAMPLES;i++) {
            struct Task t={.id=i+101,.argument_count=6},out;
            struct Worker *chosen=NULL;
            strcpy(t.command,"/opt/idr/idr-workload-auto");
            for (int j=0;j<6;j++) strcpy(t.arguments[j],a[j]);
            assert(submit_task(&mgr,&t));
            uint64_t start=ns();
            assert(schedule_next_task_for_worker(&s,&out,1,&chosen));
            uint64_t end=ns();
            assert(chosen->id==1 && out.id==t.id);
            assert(worker_release_task(&reg,1,t.id));
            if (i>=0) values[i]=end-start;
        }
        qsort(values,SAMPLES,sizeof(*values),cmp);
        printf("%d,%d,%llu,%llu,%llu\n",count,SAMPLES,
               (unsigned long long)values[SAMPLES/2],
               (unsigned long long)values[(SAMPLES*95+99)/100-1],
               (unsigned long long)empty[SAMPLES/2]);
        destroy_worker_registry(&reg); destroy_worker_pool(&pool); destroy_task_queue(&mgr.queue);
    }
}
