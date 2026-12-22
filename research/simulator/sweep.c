/* Phase 1B: online placement of synthetic independent jobs on serial lanes.
 * Simulated times, never physical hardware timings. See phase1b-protocol.md. */
#include "device_cost.h"
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_JOBS 100000
#define MAX_LANES 5
#define POLICY_COUNT 6
#define WORKLOAD_COUNT 5
typedef uint64_t Time;
enum { CPU, GPU };
enum { RR, RANDOM, LEAST_COUNT, GPU_FIRST, STATIC_EFT, ADAPTIVE };
typedef struct { unsigned cpu, gpu; } Config;
static const Config configs[] = {{1,1}, {4,1}, {1,4}, {2,2}};
static const char *policies[] = {"rr","random","least_count","gpu_first","static_eft","adaptive"};
static const Time initial[2][3] = {{100,900,300},{200,100,400}};
static const Time actual[2][3] = {{80,1000,320},{220,70,500}};
typedef struct { Time arrival; unsigned kind, noise; } Job;
typedef struct { Time end, compute, prediction; unsigned kind; int next; } Event;
typedef struct {
    int head, last;
    unsigned count, type;
    Time tail, busy, predicted, head_started;
} Lane;
typedef struct {
    Time span, p50, p95, p99, maxwait;
    uint64_t sum_latency, sum_abs_error, underestimated, assigned[2], busy[2];
} Result;

static Job trace[MAX_JOBS];
static Event events[MAX_JOBS];
static Time latency[MAX_JOBS];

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
                   Time estimate[2][3], int adaptive)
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
            Time *m = &estimate[lane->type][e.kind];
            *m = (3 * *m + e.compute + 2) / 4;
        }
        assert(lane->count > 0 && lane->predicted >= e.prediction);
        lane->predicted -= e.prediction;
        lane->head = e.next;
        lane->count--;
        lane->head_started = e.end;
        if (lane->head < 0) {
            assert(lane->count == 0 && lane->predicted == 0);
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

static Result simulate(Config config, unsigned n, unsigned policy, uint32_t seed)
{
    unsigned count = config.cpu + config.gpu;
    assert(config.cpu && config.gpu && count <= MAX_LANES && n > 0 && n <= MAX_JOBS);
    assert(policy < POLICY_COUNT);
    Lane lanes[MAX_LANES] = {0};
    Time estimate[2][3];
    memcpy(estimate, initial, sizeof estimate);
    uint32_t coin = seed ^ UINT32_C(0x9e3779b9);
    if (!coin) coin = 1;
    Result r = {0};
    for (unsigned d = 0; d < count; d++) {
        lanes[d].head = lanes[d].last = -1;
        lanes[d].type = d < config.cpu ? CPU : GPU;
    }

    for (unsigned i = 0; i < n; i++) {
        const Job j = trace[i];
        const Time now = j.arrival;
        retire(lanes, count, now, estimate, policy == ADAPTIVE);
        struct IdrDeviceCandidate candidates[MAX_LANES];
        for (unsigned d = 0; d < count; d++) {
            unsigned type = lanes[d].type;
            candidates[d] = (struct IdrDeviceCandidate){
                d, 1, estimate_wait(&lanes[d], now),
                estimate[type][j.kind], transfer(type, j.kind)
            };
        }
        unsigned chosen;
        if (policy == RR) chosen = i % count;
        else if (policy == RANDOM) chosen = bounded(&coin, count);
        else if (policy == LEAST_COUNT || policy == GPU_FIRST) {
            chosen = policy == GPU_FIRST ? config.cpu : 0;
            for (unsigned d = chosen + 1; d < count; d++)
                if (lanes[d].count < lanes[chosen].count) chosen = d;
        } else {
            struct IdrDeviceChoice choice;
            if (!idr_device_choose(candidates, count, &choice)) abort();
            chosen = choice.device_id;
        }
        assert(chosen < count);
        Lane *lane = &lanes[chosen];
        unsigned type = lane->type;
        /* The simulator knows the true tail to model execution, but only
         * predicted queue and completed observations were used above. */
        Time wait = lane->tail > now ? lane->tail - now : 0;
        Time predicted_wait = candidates[chosen].queue_us;
        r.sum_abs_error += wait > predicted_wait ? wait - predicted_wait : predicted_wait - wait;
        r.underestimated += wait > predicted_wait;
        Time compute = actual[type][j.kind] * j.noise / 100;
        Time duration = compute + candidates[chosen].transfer_us;
        Time prediction = candidates[chosen].compute_us + candidates[chosen].transfer_us;
        lane->tail = now + wait + duration;
        lane->busy += duration;
        lane->predicted += prediction;
        events[i] = (Event){lane->tail, compute, prediction, j.kind, -1};
        if (lane->count++) events[lane->last].next = (int)i;
        else { lane->head = (int)i; lane->head_started = now; }
        lane->last = (int)i;
        latency[i] = wait + duration;
        r.sum_latency += latency[i];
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
    assert(r.p50 <= r.p95 && r.p95 <= r.p99 && r.p99 <= r.span);
    return r;
}

static void self_test(void)
{
    const Config config = {1,1};
    trace[0] = (Job){0,0,100};
    trace[1] = (Job){0,0,100};
    Result r = simulate(config, 1, RR, 1);
    assert(r.span == 80 && r.p50 == 80 && r.p95 == 80 && r.p99 == 80);
    assert(r.busy[CPU] == 80 && !r.busy[GPU] && r.maxwait == 0);
    r = simulate(config, 2, GPU_FIRST, 1);
    assert(r.span == 520 && r.p50 == 260 && r.p95 == 520 && r.p99 == 520);
    assert(r.sum_latency == 780 && r.maxwait == 260 && r.busy[GPU] == 520);
    assert(r.sum_abs_error == 20 && r.underestimated == 1);
    trace[1].arrival = 250;
    r = simulate(config, 2, GPU_FIRST, 1);
    assert(r.maxwait == 10 && r.sum_abs_error == 10 && r.underestimated == 1);
    r = simulate(config, 2, ADAPTIVE, 1);
    assert(r.assigned[CPU] == 2 && r.span == 330);
    /* Exercise chronological completion and exact EWMA rounding. */
    Lane lanes[2] = {{.head=0,.last=0,.count=1,.type=CPU,.predicted=100},
                     {.head=1,.last=1,.count=1,.type=CPU,.predicted=100}};
    events[0] = (Event){100,200,100,0,-1};
    events[1] = (Event){50,40,100,0,-1};
    Time estimate[2][3]; memcpy(estimate, initial, sizeof estimate);
    retire(lanes, 2, 49, estimate, 1);
    assert(estimate[CPU][0] == 100 && lanes[0].count == 1 && lanes[1].count == 1);
    retire(lanes, 2, 100, estimate, 1);
    assert(estimate[CPU][0] == 114 && !lanes[0].count && !lanes[1].count);
    puts("PASS: known FIFO metrics, overrun, placement, completed-only chronological EWMA");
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
    unsigned id, n, first, seeds;
    if (argc != 5 ||
        !parse_unsigned(argv[1], 0, 3, &id) ||
        !parse_unsigned(argv[2], 1, MAX_JOBS, &n) ||
        !parse_unsigned(argv[3], 1, 1000000, &first) ||
        !parse_unsigned(argv[4], 1, 100, &seeds)) {
        fprintf(stderr, "usage: %s config_id tasks first_seed seed_count | --self-test\n", argv[0]);
        return 2;
    }
    Config config = configs[id];
    puts("mode,config,cpu_lanes,gpu_lanes,seed,workload,n,trace_hash,policy,span_us,tasks_s,mean_latency_us,p50_us,p95_us,p99_us,maxwait_us,cpu_util,gpu_util,cpu_tasks,gpu_tasks,mean_abs_wait_error_us,underestimated_wait_count");
    for (unsigned seed = first; seed < first + seeds; seed++)
        for (unsigned w = 0; w < WORKLOAD_COUNT; w++) {
            uint64_t hash = make_trace(w, n, seed);
            for (unsigned p = 0; p < POLICY_COUNT; p++) {
                Result r = simulate(config, n, p, seed);
                printf("simulated,%u,%u,%u,%u,%u,%u,%016" PRIx64 ",%s,%" PRIu64 ",%.6f,%.6f,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%.6f,%.6f,%" PRIu64 ",%" PRIu64 ",%.6f,%" PRIu64 "\n",
                    id,config.cpu,config.gpu,seed,w,n,hash,policies[p],r.span,
                    n*1e6/r.span,(double)r.sum_latency/n,r.p50,r.p95,r.p99,r.maxwait,
                    (double)r.busy[CPU]/(config.cpu*r.span),(double)r.busy[GPU]/(config.gpu*r.span),
                    r.assigned[CPU],r.assigned[GPU],(double)r.sum_abs_error/n,r.underestimated);
            }
        }
    return ferror(stdout) ? 1 : 0;
}
