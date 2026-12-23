/* Phase 2: online placement of synthetic independent jobs on serial lanes.
 * Simulated times, never physical hardware timings. See phase2-protocol.md. */
#include "device_cost.h"
#include "device_feedback.h"
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_JOBS 100000
#define MAX_LANES 5
#define POLICY_COUNT 5
#define WORKLOAD_COUNT 5
typedef uint64_t Time;
enum { CPU, GPU };
enum { STATIC_EFT, ADAPTIVE, SHRINK, RISK, CONFIDENCE };
typedef struct { unsigned cpu, gpu; } Config;
static const Config configs[] = {{1,1}, {4,1}, {1,4}, {2,2}};
static const char *policies[] = {"static_eft","adaptive","shrink","risk","confidence"};
static const Time initial[2][3] = {{100,900,300},{200,100,400}};
static const Time actual[2][3] = {{80,1000,320},{220,70,500}};
typedef struct { Time arrival; unsigned kind, noise; } Job;
typedef struct { Time end, compute, prediction, residual_sq; unsigned kind; int next; } Event;
typedef struct {
    int head, last;
    unsigned count, type;
    Time tail, busy, predicted, head_started, residual_sq;
} Lane;
typedef struct {
    Time span, p50, p95, p99, second_p95, maxwait;
    uint64_t sum_latency, sum_abs_error, underestimated, assigned[2], busy[2], sum_margin;
} Result;

static Job trace[MAX_JOBS];
static Event events[MAX_JOBS];
static Time latency[MAX_JOBS], second[MAX_JOBS];

static uint32_t draw(uint32_t *state)
{
    *state ^= *state << 13; *state ^= *state >> 17; *state ^= *state << 5;
    return *state;
}

static unsigned bounded(uint32_t *state, unsigned n)
{
    uint32_t x, threshold = (uint32_t)(0u - n) % n;
    do { x = draw(state); } while (x < threshold);
    return x % n;
}

static Time transfer(unsigned type, unsigned kind)
{
    return type == GPU ? (kind == 2 ? 600 : 40) : 0;
}

static uint64_t make_trace(unsigned workload, unsigned n, uint32_t seed)
{
    Time now = 0;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (unsigned i = 0; i < n; i++) {
        if (i) now += workload == 4 ? (i % 20 == 0 ? 3000 : 0) : bounded(&seed, 301);
        unsigned kind = workload < 3 ? workload : bounded(&seed, 3);
        unsigned noise = 80 + bounded(&seed, 41);
        trace[i] = (Job){now, kind, noise};
        /* Explicit integer fields, independent of padding or byte order. */
        const uint64_t fields[] = {now, kind, noise};
        for (unsigned k = 0; k < 3; k++)
            for (unsigned b = 0; b < 8; b++) {
                hash ^= (fields[k] >> (8*b)) & UINT64_C(255);
                hash *= UINT64_C(1099511628211);
            }
    }
    return hash;
}

/* Only retire events already observed. Apply the EWMA chronologically across
 * lanes (lane ID breaks ties), never by iterating through future jobs. */
static void retire(Lane *lanes, unsigned count, Time now,
                   struct IdrFeedback feedback[2][3], int adaptive)
{
    for (;;) {
        int chosen = -1;
        for (unsigned d = 0; d < count; d++) {
            int h = lanes[d].head;
            if (h >= 0 && events[h].end <= now &&
                (chosen < 0 || events[h].end < events[lanes[chosen].head].end))
                chosen = (int)d;
        }
        if (chosen < 0) return;
        Lane *lane = &lanes[chosen];
        Event e = events[lane->head];
        if (adaptive) {
            assert(e.compute <= UINT32_MAX);
            idr_feedback_observe(&feedback[lane->type][e.kind], (uint32_t)e.compute);
        }
        assert(lane->count > 0 && lane->predicted >= e.prediction);
        lane->predicted -= e.prediction;
        assert(lane->residual_sq >= e.residual_sq);
        lane->residual_sq -= e.residual_sq;
        lane->head = e.next;
        lane->count--;
        lane->head_started = e.end;
        if (lane->head < 0) {
            assert(lane->count == 0 && lane->predicted == 0 && lane->residual_sq == 0);
            lane->last = -1;
        }
    }
}

static Time estimate_wait(const Lane *lane, Time now)
{
    if (lane->head < 0) return 0;
    assert(now >= lane->head_started);
    Time elapsed = now - lane->head_started;
    Time predicted_head = events[lane->head].prediction;
    Time credited = elapsed < predicted_head ? elapsed : predicted_head;
    assert(lane->predicted >= credited);
    return lane->predicted - credited;
}

static int compare_time(const void *a, const void *b)
{
    Time x = *(const Time *)a, y = *(const Time *)b;
    return (x > y) - (x < y);
}

static void init_feedback(struct IdrFeedback feedback[2][3])
{
    for (unsigned d=0; d<2; d++)
        for (unsigned k=0; k<3; k++)
            idr_feedback_init(&feedback[d][k], (uint32_t)initial[d][k]);
}

static unsigned multiplier(unsigned regime, unsigned type, unsigned i, unsigned n)
{
    if (regime==1 && i>=n/2 && type==GPU) return 3;
    if (regime==2) return (i/1000)%2 ? (type==GPU ? 3 : 1) : (type==CPU ? 2 : 1);
    return 1;
}

static Result simulate(Config config, unsigned n, unsigned policy, unsigned regime)
{
    unsigned count = config.cpu + config.gpu;
    assert(config.cpu && config.gpu && count <= MAX_LANES && n > 0 && n <= MAX_JOBS);
    assert(policy < POLICY_COUNT);
    Lane lanes[MAX_LANES] = {0};
    struct IdrFeedback feedback[2][3];
    init_feedback(feedback);
    int regularized = policy==SHRINK || policy==CONFIDENCE;
    int risk = policy==RISK || policy==CONFIDENCE;
    Result r = {0};
    for (unsigned d = 0; d < count; d++) {
        lanes[d].head = lanes[d].last = -1;
        lanes[d].type = d < config.cpu ? CPU : GPU;
    }

    for (unsigned i = 0; i < n; i++) {
        const Job j = trace[i];
        const Time now = j.arrival;
        retire(lanes, count, now, feedback, policy != STATIC_EFT);
        struct IdrDeviceCandidate candidates[MAX_LANES];
        Time service[MAX_LANES], margins[MAX_LANES];
        uint64_t squares[MAX_LANES];
        for (unsigned d = 0; d < count; d++) {
            unsigned type = lanes[d].type;
            const struct IdrFeedback *f = &feedback[type][j.kind];
            service[d] = idr_feedback_mean(f, regularized);
            squares[d] = risk ? (uint64_t)f->residual_us * f->residual_us : 0;
            margins[d] = risk ? idr_feedback_margin(lanes[d].residual_sq, f->residual_us) : 0;
            candidates[d] = (struct IdrDeviceCandidate){
                d, 1, estimate_wait(&lanes[d], now),
                service[d] + margins[d], transfer(type, j.kind)
            };
        }
        struct IdrDeviceChoice choice;
        if (!idr_device_choose(candidates, count, &choice)) abort();
        unsigned chosen = choice.device_id;
        assert(chosen < count);
        Lane *lane = &lanes[chosen];
        unsigned type = lane->type;
        /* The simulator knows the true tail to model execution, but only
         * predicted queue and completed observations were used above. */
        Time wait = lane->tail > now ? lane->tail - now : 0;
        Time predicted_wait = candidates[chosen].queue_us;
        r.sum_abs_error += wait > predicted_wait ? wait - predicted_wait : predicted_wait - wait;
        r.underestimated += wait > predicted_wait;
        Time compute = actual[type][j.kind] * multiplier(regime,type,i,n) * j.noise / 100;
        Time duration = compute + candidates[chosen].transfer_us;
        Time prediction = service[chosen] + candidates[chosen].transfer_us;
        r.sum_margin += margins[chosen];
        lane->tail = now + wait + duration;
        lane->busy += duration;
        lane->predicted += prediction;
        lane->residual_sq += squares[chosen];
        events[i] = (Event){lane->tail, compute, prediction, squares[chosen], j.kind, -1};
        if (lane->count++) events[lane->last].next = (int)i;
        else { lane->head = (int)i; lane->head_started = now; }
        lane->last = (int)i;
        latency[i] = wait + duration;
        r.sum_latency += latency[i];
        if (i>=n/2) second[i-n/2] = latency[i];
        if (wait > r.maxwait) r.maxwait = wait;
        r.assigned[type]++;
    }
    Time end = 0;
    for (unsigned d = 0; d < count; d++) {
        if (lanes[d].tail > end) end = lanes[d].tail;
        r.busy[lanes[d].type] += lanes[d].busy;
    }
    r.span = end - trace[0].arrival;
    assert(r.span > 0 && r.assigned[CPU] + r.assigned[GPU] == n);
    assert(r.busy[CPU] <= config.cpu * r.span && r.busy[GPU] <= config.gpu * r.span);
    qsort(latency, n, sizeof(Time), compare_time);
    r.p50 = latency[(50*n-1)/100];
    r.p95 = latency[(95*n-1)/100];
    r.p99 = latency[(99*n-1)/100];
    unsigned second_n = n-n/2;
    qsort(second, second_n, sizeof(Time), compare_time);
    r.second_p95 = second[(95*second_n-1)/100];
    assert(r.p50 <= r.p95 && r.p95 <= r.p99 && r.p99 <= r.span);
    return r;
}

static void self_test(void)
{
    const Config config = {1,1};
    trace[0] = (Job){0,0,100};
    trace[1] = (Job){0,0,100};
    for (unsigned p=0; p<POLICY_COUNT; p++) {
        Result r=simulate(config,2,p,0);
        assert(r.span==160 && r.p50==80 && r.p95==160 && r.second_p95==160);
        assert(r.assigned[CPU]==2 && r.maxwait==80);
        assert((r.sum_margin>0)==(p==RISK || p==CONFIDENCE));
    }
    trace[1].arrival=250;
    Result r=simulate(config,2,ADAPTIVE,0);
    assert(r.assigned[CPU]==2 && r.span==330);
    Lane lanes[2]={{.head=0,.last=0,.count=1,.type=CPU,.predicted=100,.residual_sq=9},
                   {.head=1,.last=1,.count=1,.type=CPU,.predicted=100,.residual_sq=16}};
    events[0]=(Event){100,200,100,9,0,-1};
    events[1]=(Event){50,40,100,16,0,-1};
    struct IdrFeedback feedback[2][3]; init_feedback(feedback);
    retire(lanes,2,49,feedback,1);
    assert(feedback[CPU][0].samples==0 && lanes[0].count==1 && lanes[1].count==1);
    retire(lanes,2,100,feedback,1);
    assert(feedback[CPU][0].mean_us==114 && feedback[CPU][0].samples==2);
    assert(!lanes[0].count && !lanes[1].count && !lanes[0].residual_sq && !lanes[1].residual_sq);
    assert(multiplier(1,GPU,5000,10000)==3 && multiplier(1,GPU,4999,10000)==1);
    assert(multiplier(2,CPU,0,10000)==2 && multiplier(2,GPU,1000,10000)==3);
    puts("PASS: FIFO, all policies, chronological feedback, queue-risk removal, drift boundaries");
}

static int parse_unsigned(const char *s, unsigned min, unsigned max, unsigned *out)
{
    if (!*s || *s < '0' || *s > '9') return 0;
    char *end;
    errno = 0;
    unsigned long n = strtoul(s, &end, 10);
    if (errno || *end || n < min || n > max) return 0;
    *out = (unsigned)n;
    return 1;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--self-test")) {
        self_test();
        return 0;
    }
    unsigned id, n, first, seeds, regime;
    if (argc != 6 ||
        !parse_unsigned(argv[1], 0, 3, &id) ||
        !parse_unsigned(argv[2], 1, MAX_JOBS, &n) ||
        !parse_unsigned(argv[3], 1, 1000000, &first) ||
        !parse_unsigned(argv[4], 1, 100, &seeds) ||
        !parse_unsigned(argv[5], 0, 2, &regime)) {
        fprintf(stderr, "usage: %s config_id tasks first_seed seed_count regime | --self-test\n", argv[0]);
        return 2;
    }
    Config config = configs[id];
    puts("mode,config,cpu_lanes,gpu_lanes,seed,workload,n,trace_hash,policy,regime,span_us,tasks_s,mean_latency_us,p50_us,p95_us,p99_us,maxwait_us,cpu_util,gpu_util,cpu_tasks,gpu_tasks,mean_abs_wait_error_us,underestimated_wait_count,second_p95_us,mean_margin_us");
    for (unsigned seed = first; seed < first + seeds; seed++)
        for (unsigned w = 0; w < WORKLOAD_COUNT; w++) {
            uint64_t hash = make_trace(w, n, seed);
            for (unsigned p = 0; p < POLICY_COUNT; p++) {
                Result r = simulate(config, n, p, regime);
                printf("simulated,%u,%u,%u,%u,%u,%u,%016" PRIx64 ",%s,%u,%" PRIu64 ",%.6f,%.6f,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%.6f,%.6f,%" PRIu64 ",%" PRIu64 ",%.6f,%" PRIu64 ",%" PRIu64 ",%.6f\n",
                    id,config.cpu,config.gpu,seed,w,n,hash,policies[p],regime,r.span,
                    n*1e6/r.span,(double)r.sum_latency/n,r.p50,r.p95,r.p99,r.maxwait,
                    (double)r.busy[CPU]/(config.cpu*r.span),(double)r.busy[GPU]/(config.gpu*r.span),
                    r.assigned[CPU],r.assigned[GPU],(double)r.sum_abs_error/n,r.underestimated,r.second_p95,(double)r.sum_margin/n);
            }
        }
    return ferror(stdout) ? 1 : 0;
}
