#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include "scheduler.h"
#include "worker_registration.h"

#define CPU "/opt/id/idr-workload"
#define CUDA "/opt/id/idr-workload-cuda"
#define AUTO "/opt/id/idr-workload-auto"

static struct Task task(int id,int pri,const char *kind,const char *size)
{
    struct Task t={.id=id,.priority=pri,.argument_count=6};
    strcpy(t.command,AUTO);
    const char *a[]={"auto",kind,size,"3001","0","1"};
    for(int i=0;i<6;i++) strcpy(t.arguments[i],a[i]);
    return t;
}
static void fixture(const char *path,const char *suffix)
{
    FILE *f=fopen(path,"w");
    assert(f);
    fputs("IDR_AUTO_PROFILE_V1\nvadd 1024 0 1 cpu 10 2 0\n"
          "vadd 1024 0 1 cuda 10 1 100\n"
          "matmul 512 0 1 cpu 1000 100 0\n"
          "matmul 512 0 1 cuda 10 10 10\n",f);
    fputs(suffix,f); assert(!fclose(f));
}
int main(void)
{
    char path[]="/tmp/idr-auto-profile-XXXXXX";
    int fd=mkstemp(path); assert(fd>=0); close(fd);
    struct IdrAutoProfile profile;
    fixture(path,"");
    assert(idr_auto_load(&profile,path) && profile.count==4);
    struct Task a=task(1,10,"vadd","1024"), b=task(2,9,"matmul","512"), wire;
    assert(idr_auto_resolve(&a,0,&wire) && !strcmp(wire.command,CPU) && wire.argument_count==6);
    assert(idr_auto_resolve(&a,1,&wire) && !strcmp(wire.command,CUDA) && wire.argument_count==7);
    assert(!strcmp(a.command,AUTO) && !strcmp(a.arguments[0],"auto") && a.argument_count==6);
    struct Task malformed=a; strcpy(malformed.arguments[4],"-1"); assert(!idr_auto_task_valid(&malformed));
    strcpy(malformed.arguments[4],"0"); strcpy(malformed.command,"idr-workload-auto"); assert(!idr_auto_task_valid(&malformed));
    fixture(path,"vadd 1024 0 1 cuda 5 5 5\n"); assert(!idr_auto_load(&profile,path) && !profile.count);
    fixture(path,"reduce 8 0 1 cpu 1 1 0\n"); assert(!idr_auto_load(&profile,path));
    fixture(path,"reduce 8 0 1 cpu 1 1 1\n"); assert(!idr_auto_load(&profile,path));
    fixture(path,""); assert(idr_auto_load(&profile,path)); unlink(path);
    struct Worker cpu={.id=2,.resources={100,100,1024,1024}}, gpu=cpu, legacy=cpu, parsed={0};
    cpu.id=2; gpu.id=3; legacy.id=1;
    strcpy(cpu.cpu_workload_path,CPU); strcpy(gpu.cuda_workload_path,CUDA);
    char msg[512]; int running,cap;
    assert(build_worker_registration_with_load(&cpu,0,1,msg,sizeof(msg)));
    assert(parse_worker_registration_with_load(msg,&parsed,&running,&cap));
    assert(!strcmp(parsed.cpu_workload_path,CPU) && !strcmp(idr_registration_ack(&parsed),"REGISTER_ACK|CPU_V1"));
    assert(!build_worker_registration_with_load(&cpu,0,2,msg,sizeof(msg)));
    assert(!parse_worker_registration_with_load("REGISTER|2|100|1024|0|1|CPU_V1|/bad/idr-workload-cuda",&parsed,&running,&cap));
    assert(!idr_worker_task_compatible(&legacy,&a));
    struct Task wrong=a; strcpy(wrong.command,"/else/idr-workload-auto");
    assert(!idr_worker_task_compatible(&cpu,&wrong));
    struct TaskManager mgr={0}; struct WorkerPool pool={0}; struct WorkerRegistry reg={0}; struct Scheduler s;
    assert(initialize_task_queue(&mgr.queue,16));
    assert(initialize_worker_pool(&pool,3)); assert(initialize_worker_registry(&reg,3));
    struct Worker workers[]={legacy,cpu,gpu};
    for(int i=0;i<3;i++){assert(add_worker(&pool,&workers[i]));assert(register_worker(&reg,&workers[i]));}
    initialize_scheduler(&s,&mgr,&pool); s.registry=&reg; s.auto_profile=profile;
    assert(worker_update_load(&reg,2,0,30)); assert(worker_max_running_tasks(&reg,2)==1);
    assert(submit_task(&mgr,&a) && submit_task(&mgr,&b));
    struct Worker *selected=NULL; struct Task out;
    assert(!schedule_next_task_for_worker(&s,&out,1,&selected));
    assert(schedule_next_task_for_worker(&s,&out,3,&selected) && out.id==2 && selected->id==3);
    assert(schedule_next_task_for_worker(&s,&out,2,&selected) && out.id==1 && selected->id==2);
    assert(worker_release_slot(&reg,2));
    assert(submit_task(&mgr,&b));
    /* GPU still occupied: use free dedicated CPU, not legacy CPU. */
    assert(schedule_next_task(&s,&out,&selected) && selected->id==2 && out.id==2);
    assert(worker_release_slot(&reg,2) && worker_release_slot(&reg,3));
    assert(submit_task(&mgr,&b));
    assert(!schedule_next_task_for_worker(&s,&out,2,&selected)); /* GPU preferred */
    assert(worker_running_tasks(&reg,2)==0);
    reg.workers[2].status=WORKER_UNAVAILABLE;
    assert(schedule_next_task_for_worker(&s,&out,2,&selected));
    assert(worker_release_slot(&reg,2));
    struct Task unknown=task(4,99,"vadd","2048");
    assert(submit_task(&mgr,&unknown));
    assert(!schedule_next_task(&s,&out,&selected) && mgr.queue.count==1);
    destroy_task_queue(&mgr.queue); destroy_worker_pool(&pool); destroy_worker_registry(&reg);
    puts("PASS: CPU_V1 registration, strict paired profile, durable auto intent, transfer-sensitive choice, busy/stale fallback, unknown size and legacy exclusion");
    return 0;
}
