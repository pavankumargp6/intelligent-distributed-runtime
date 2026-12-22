/* Synthetic FIFO lanes. All simulated times are microseconds. */
#include "device_cost.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <assert.h>

typedef uint64_t Time;
typedef struct { Time end, service; int kind; } Event;
static Event events[100000];
static Time latency[100000];
static uint32_t draw(uint32_t *s) {
    *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5;
    return *s;
}
static int compare(const void *a, const void *b) {
    Time x=*(const Time *)a, y=*(const Time *)b;
    return (x>y)-(x<y);
}
static void run(int policy,int workload,int n,int seed) {
    const char *names[]={"rr","random","least_count","gpu_first","static_eft","adaptive"};
    Time estimate[2][3]={{100,900,300},{200,100,400}};
    const Time actual[2][3]={{80,1000,320},{220,70,500}};
    Time tail[2]={0}, busy[2]={0}, predicted[2]={0}, now=0, maxwait=0;
    int head[2]={-1,-1}, last[2]={-1,-1}, count[2]={0}, next[100000];
    uint32_t trace=seed, coin=seed+12345;
    for(int i=0;i<n;i++) {
        if(i) now+=workload==4 ? (i%20==0?3000:0) : draw(&trace)%301;
        int k=workload<3?workload:(int)(draw(&trace)%3);
        Time noise=80+draw(&trace)%41;
        struct IdrDeviceCandidate c[2];
        for(int d=0;d<2;d++) {
            /* Only completed jobs supply service observations. */
            while(head[d]>=0 && events[head[d]].end<=now) {
                Event e=events[head[d]];
                Time *m=&estimate[d][e.kind];
                if(policy==5) *m=(3*(*m)+e.service+2)/4;
                head[d]=next[head[d]]; count[d]--;
            }
            if(!count[d]) predicted[d]=now;
            c[d]=(struct IdrDeviceCandidate){d,1,predicted[d]>now?predicted[d]-now:0,
                                            estimate[d][k],d?(k==2?600:40):0};
        }
        int d;
        if(policy==0) d=i%2;
        else if(policy==1) d=draw(&coin)%2;
        else if(policy==2) d=count[1]<count[0];
        else if(policy==3) d=1;
        else {
            struct IdrDeviceChoice choice;
            if(!idr_device_choose(c,2,&choice)) abort();
            d=choice.device_id;
        }
        Time wait=tail[d]>now?tail[d]-now:0;
        if(wait>maxwait) maxwait=wait;
        Time service=actual[d][k]*noise/100;
        Time duration=service+c[d].transfer_us;
        busy[d]+=duration; tail[d]=now+wait+duration;
        predicted[d]=now+c[d].queue_us+c[d].compute_us+c[d].transfer_us;
        events[i]=(Event){tail[d],service,k}; next[i]=-1;
        if(count[d]++) next[last[d]]=i; else head[d]=i;
        last[d]=i; latency[i]=wait+duration;
    }
    Time span=tail[0]>tail[1]?tail[0]:tail[1];
    assert(busy[0]<=span && busy[1]<=span);
    qsort(latency,n,sizeof(Time),compare);
    printf("%d,%d,%d,%s,%llu,%.6f,%llu,%llu,%llu,%.6f,%.6f\n",seed,workload,n,names[policy],
           (unsigned long long)span,n*1e6/span,(unsigned long long)latency[(95*n-1)/100],
           (unsigned long long)latency[(99*n-1)/100],(unsigned long long)maxwait,
           (double)busy[0]/span,(double)busy[1]/span);
}
int main(void) {
    int n, seeds; char extra;
    if(scanf("%6d %3d %c",&n,&seeds,&extra)!=2 || n<1 || n>100000 || seeds<1 || seeds>100) return 2;
    puts("seed,workload,n,policy,span_us,tasks_s,p95_us,p99_us,maxwait_us,cpu_util,gpu_util");
    for(int s=1;s<=seeds;s++) for(int w=0;w<5;w++) for(int p=0;p<6;p++) run(p,w,n,s);
    return 0;
}
